// SPDX-License-Identifier: LGPL-2.1-only WITH AdditionRef-Terni-linking-exception
// Copyright (C) 2026 Rafał Zając
// A tick that does not block: begin_tick() / tick_ready() / end_tick(). A host that
// issues its commands while the previous tick runs (writes, partial writes, inherit-field
// writes, timed modifiers) gets exactly the state of a host that calls tick() and issues
// them afterwards: per tick, in tick_result(), modifier totals, saves and the final hash.
// So does one whose entities die, with their modifiers, in the tick it issues them in.
// During a tick, tick_result() keeps the last collected tick's results. CI also runs this
// test under synchronization validation.
#include <cstdio>
#include <span>
#include <string>
#include <vector>

#include "terni/fixed.hpp"
#include "terni/game.hpp"
#include "terni/vk_context.hpp"

using namespace terni;

static int failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            ++failures;                                                   \
        }                                                                 \
    } while (0)

const char* GROW = R"(
void main() {
    FOR_EACH_TOWN(t) {
        town_pop[t] += 1 + town_stock[t * TOWN_STOCK_SIZE] + town_mod_tax(t) / 64;
        town_seen[t] = town_mod_tax(t);
    }
}
)";

constexpr uint32_t REALMS = 3, TOWNS = 24, TICKS = 40;

struct World {
    std::unique_ptr<Game> game;
    uint32_t realm, town, tax, levy;
};

World make_world() {
    WorldBuilder b;
    World w;
    w.realm = b.entity("realm", 4);
    w.town = b.entity("town", 32);
    b.field(w.town, "owner", FieldType::Ref, "realm");
    b.field(w.town, "pop", FieldType::Int);
    b.field(w.town, "seen", FieldType::Rate);
    b.field(w.town, "stock", FieldType::Int, "", 4);
    w.tax = b.modifier_key("tax", w.town, FieldType::Rate, "owner");
    w.levy = b.bundle("levy", {{w.tax, fx::rate(1, 10)}});
    b.stage("grow", "town", GROW);
    for (uint32_t r = 0; r < REALMS; ++r) b.create(w.realm);
    for (uint32_t t = 0; t < TOWNS; ++t) b.set(w.town, b.create(w.town), "owner", t % REALMS);
    w.game = b.finish();
    return w;
}

// The host's commands before tick k: the same on both sides.
void commands(GameSim& sim, const World& w, uint32_t k) {
    if (k % 3 == 0) sim.write_field(w.town, "stock", k % TOWNS, 0, {int32_t(k)});
    if (k % 4 == 1) sim.write_field(w.town, "owner", (k * 5) % TOWNS, {int32_t((k / 4) % REALMS)});
    if (k % 5 == 2) sim.add_modifier(w.levy, w.realm, k % REALMS, fx::rate(int32_t(k % 3) + 1), 3);  // timed
    if (k % 7 == 3) sim.add_modifier(w.levy, w.town, (k * 3) % TOWNS);
    if (k % 6 == 5) sim.write_field(w.town, "stock", k % TOWNS, 0, {0});
}

std::vector<int32_t> totals(GameSim& sim, const World& w) {
    std::vector<int32_t> out;
    for (uint32_t t = 0; t < TOWNS; ++t) out.push_back(sim.modifier_total(w.tax, w.town, t));
    return out;
}

std::vector<int32_t> result(GameSim& sim, uint32_t id) {
    const auto r = sim.tick_result(id);
    return {r.begin(), r.end()};
}

uint64_t state_hash(GameSim& sim) { return combine(hash_fields(sim.snapshot())); }

// Results stay readable as long as tick_result() says (until the tick after the next one
// begins), also when readbacks are added meanwhile, which takes larger buffers.
void results_outlive_new_readbacks(uint32_t device) {
    constexpr uint32_t N = 200000;
    WorldBuilder b;
    const uint32_t realm = b.entity("realm", 2), pop = b.entity("pop", N);
    b.field(pop, "home", FieldType::Ref, "realm");
    b.field(pop, "age", FieldType::Int);
    b.field(pop, "more", FieldType::Int);
    const uint32_t zeal = b.modifier_key("zeal", pop, FieldType::Int, "home");
    b.stage("age", "pop", "void main() { FOR_EACH_POP(i) { pop_age[i] += int(i) + 1; } }");
    b.create_rows(realm, 2);
    b.create_rows(pop, N);
    const auto game = b.finish();
    CHECK(game->ok());
    // the ages after `ticks` ticks
    const auto holds = [&](std::span<const int32_t> ages, int32_t ticks) {
        for (uint32_t i = 0; i < N; ++i)
            if (ages[i] != int32_t(i + 1) * ticks) return false;
        return ages.size() == N;
    };
    for (int way = 0; way < 4; ++way) {  // what adds the readbacks, and whether a tick is in flight
        const auto add = [&](GameSim& sim, const char* field) {
            if (way < 2) sim.modifier_total(zeal, pop, 5);  // the first total that is inherited
            else sim.read_each_tick(pop, field);
        };
        GameSim sim(*game, device);
        const uint32_t id = sim.read_each_tick(pop, "age");
        sim.tick();
        const auto one = sim.tick_result(id);
        sim.tick();
        const auto two = sim.tick_result(id);
        if (way % 2 == 0) {
            add(sim, "home"), add(sim, "more");
            CHECK(holds(one, 1) && holds(two, 2) && holds(sim.tick_result(id), 2));
            sim.begin_tick();
            CHECK(holds(two, 2) && holds(sim.tick_result(id), 2));
            sim.end_tick();
        } else {
            sim.begin_tick();
            add(sim, "home"), add(sim, "more");  // collect the tick
        }
        const auto three = sim.tick_result(id);
        CHECK(holds(two, 2) && holds(three, 3));
        if (way % 2 == 0) sim.tick();
        else sim.tick_checked();
        CHECK(holds(three, 3) && holds(sim.tick_result(id), 4));
        for (int t = 5; t < 8; ++t) {
            sim.tick();
            CHECK(holds(sim.tick_result(id), t));
        }
    }
}

// Rows that die take their modifiers with them when their tick is collected. Modifier calls
// made while that tick runs must act after that, as they would after tick(): the same
// instances live on, in the same slots, and a full store refuses the same calls.
void modifiers_of_rows_that_die(uint32_t device) {
    WorldBuilder w;
    const uint32_t realm = w.entity("realm", 4), army = w.entity("army", 32);
    w.field(realm, "ask", FieldType::Count);
    w.field(realm, "gold", FieldType::Int);
    w.field(army, "power", FieldType::Int);
    w.entity_dynamic(army);
    w.spawn(army, "realm", "ask");
    const uint32_t might = w.modifier_key("might", army, FieldType::Int);
    const uint32_t tax = w.modifier_key("tax", realm, FieldType::Int);
    const uint32_t boost = w.bundle("boost", {{might, 7}}), levy = w.bundle("levy", {{tax, 3}});
    w.modifier_capacity(5);  // some calls find it full
    w.stage("fight", "army",
            "void main() { FOR_EACH_ARMY(a) { army_power[a] += 1 + army_mod_might(a); "
            "if ((terni.tick * 7u + a) % 5u == 0u) army_destroy(a); } }");
    w.stage("recruit", "realm",
            "void main() { FOR_EACH_REALM(r) { realm_gold[r] += realm_mod_tax(r); realm_ask[r] = (terni.tick + r) % 2u; } }");
    w.create_rows(realm, 4);
    w.create_rows(army, 12);
    const auto game = w.finish();
    CHECK(game->ok());

    // What each command answered, as numbers: handles, and whether they were found.
    using Log = std::vector<uint32_t>;
    const auto commands = [&](GameSim& sim, uint32_t k, std::vector<ModifierHandle>& held, Log& log) {
        const auto add = [&](uint32_t bundle, uint32_t entity, uint32_t row, uint32_t duration) {
            held.push_back(sim.add_modifier(bundle, entity, row, fx::ONE, duration));
            log.push_back(held.back().slot), log.push_back(held.back().version);
        };
        if (k % 5 == 3) log.push_back(sim.remove_modifier(held[k * 3 % held.size()]));
        add(boost, army, k * 5 % 12, 0);  // on a row that may just have died
        if (k % 4 == 2) add(levy, realm, k % 4, 3);
        if (k % 3 == 1) log.push_back(sim.set_modifier_scale(held[k * 7 % held.size()], fx::rate(2)));
    };
    GameSimOptions o;
    o.device = int(device);
    GameSim a(*game, o), b(*game, o);
    std::vector<ModifierHandle> a_held, b_held;
    Log a_log, b_log;
    bool full = false;
    commands(b, 0, b_held, b_log);
    b.begin_tick();
    for (uint32_t k = 0; k < TICKS; ++k) {
        commands(a, k, a_held, a_log);
        a.tick();
        if (k + 1 < TICKS) commands(b, k + 1, b_held, b_log);  // while tick k runs
        b.end_tick();
        if (k + 1 < TICKS) b.begin_tick();
    }
    for (const ModifierHandle& h : a_held) full |= !h.valid();
    CHECK(full);  // the store was full at some point, so that is tested too
    CHECK(a_log == b_log);
    CHECK(a.modifier_count() == b.modifier_count());
    CHECK(combine(a.field_hashes()) == combine(b.field_hashes()));
    CHECK(a.save() == b.save());
}

int main() {
    const World w = make_world();
    for (const auto& e : w.game->errors) std::printf("  %s\n", e.text().c_str());
    for (const auto& x : w.game->warnings) std::printf("  warning: %s\n", x.text().c_str());
    if (!w.game->ok()) return 1;

    std::vector<uint64_t> hashes;
    for (const auto& d : VulkanContext::list_devices()) {
        if (!d.usable) continue;
        std::printf("device %u: %s\n", d.index, d.name.c_str());
        GameSimOptions o;
        o.device = int(d.index);

        results_outlive_new_readbacks(d.index);
        modifiers_of_rows_that_die(d.index);

        // ---- reference: tick() and commands between ticks
        GameSim a(*w.game, o);
        const uint32_t a_pop = a.read_each_tick(w.town, "pop"), a_seen = a.read_each_tick(w.town, "seen");
        std::vector<std::vector<int32_t>> pop(TICKS), seen(TICKS), mods(TICKS);
        std::vector<uint8_t> a_save;
        for (uint32_t k = 0; k < TICKS; ++k) {
            commands(a, w, k);
            mods[k] = totals(a, w);
            if (k == TICKS / 2) a_save = a.save();
            a.tick();
            pop[k] = result(a, a_pop);
            seen[k] = result(a, a_seen);
        }

        // ---- the same game with each tick's commands issued while the previous tick runs
        GameSim b(*w.game, o);
        const uint32_t b_pop = b.read_each_tick(w.town, "pop"), b_seen = b.read_each_tick(w.town, "seen");
        uint64_t polls = 0, reads = 0;
        bool same_results = true, same_mods = true, same_during = true;
        commands(b, w, 0);
        same_mods &= totals(b, w) == mods[0];
        reads = b.sync_reads();  // the first inherited total read the owners once; no reads after this
        b.begin_tick();
        for (uint32_t k = 1; k < TICKS; ++k) {
            CHECK(b.tick_in_flight() && b.ticks() == k - 1);
            if (k >= 2) same_during &= result(b, b_pop) == pop[k - 2];  // the last collected tick
            commands(b, w, k);  // for tick k, made while tick k-1 runs
            CHECK(b.tick_in_flight());  // no dynamic entity types: nothing had to wait
            same_mods &= totals(b, w) == mods[k];
            if (k == TICKS / 2) {
                CHECK(b.save() == a_save);  // collects tick k-1 first
                CHECK(!b.tick_in_flight() && b.ticks() == k);
                reads = b.sync_reads();  // a save reads the whole state
            }
            while (!b.tick_ready()) ++polls;
            // done on the GPU but not collected: still the last collected tick's results
            // (at the save, which collected tick k-1 already, those are tick k-1's)
            if (k >= 2) same_during &= result(b, b_pop) == pop[k == TICKS / 2 ? k - 1 : k - 2];
            b.end_tick();
            CHECK(!b.tick_in_flight() && b.ticks() == k);
            same_results &= result(b, b_pop) == pop[k - 1] && result(b, b_seen) == seen[k - 1];
            b.begin_tick();
        }
        b.end_tick();
        same_results &= result(b, b_pop) == pop[TICKS - 1] && result(b, b_seen) == seen[TICKS - 1];
        CHECK(same_results);
        CHECK(same_mods);
        CHECK(same_during);
        CHECK(b.sync_reads() == reads);
        CHECK(b.ticks() == TICKS && a.ticks() == TICKS);
        CHECK(state_hash(a) == state_hash(b));
        std::printf("  %llu polls while ticks ran\n", (unsigned long long)polls);

        // ---- calls that need the GPU state collect the tick first; one tick in flight at a time
        b.begin_tick();
        CHECK(b.read_field(w.town, "pop", 0, 1).size() == 1 && b.ticks() == TICKS + 1 && !b.tick_in_flight());
        b.begin_tick();
        b.begin_tick();  // collects the one before
        CHECK(b.ticks() == TICKS + 2 && b.tick_in_flight());
        b.end_tick();
        b.end_tick();  // nothing in flight: nothing to do
        CHECK(b.ticks() == TICKS + 3 && b.tick_ready());
        a.tick(), a.tick(), a.tick();
        CHECK(state_hash(a) == state_hash(b));
        hashes.push_back(state_hash(b));

        // ---- readbacks added and resized between ticks: each tick copies what is registered then
        {
            GameSim c(*w.game, o);
            std::vector<std::pair<uint32_t, const char*>> reads;
            auto matches = [&] {
                for (const auto& [id, field] : reads)
                    if (result(c, id) != c.read_field(w.town, field, 0, TOWNS)) return false;
                return true;
            };
            bool same = true;
            for (uint32_t k = 0; k < 14; ++k) {
                commands(c, w, k);
                if (k == 2) reads.push_back({c.read_each_tick(w.town, "pop"), "pop"});  // after ticks without any
                if (k == 5) reads.push_back({c.read_each_tick(w.town, "seen"), "seen"});  // one destination written
                c.begin_tick();
                if (k == 8) reads.push_back({c.read_each_tick(w.town, "owner"), "owner"});  // collects it first
                c.end_tick();
                if (k == 11) c.load(c.save());  // sizes the readbacks again
                if (k != 8 && k != 11) same &= matches();  // a new one has no results before its first tick
            }
            CHECK(same && reads.size() == 3);
        }

        // ---- reads, writes, saves and loads larger than the pieces they are moved in (8 MiB)
        {
            constexpr uint32_t ROWS = 2500000;
            WorldBuilder big;
            const uint32_t cell = big.entity("cell", ROWS);
            big.field(cell, "v", FieldType::Int);
            big.field(cell, "pair", FieldType::Int, "", 2);
            big.stage("add", "cell", "void main() { FOR_EACH_CELL(i) { cell_v[i] += 1; cell_pair[i * 2u] += 1; } }\n");
            std::vector<int32_t> v(ROWS), pair(2 * ROWS), other(ROWS);
            for (uint32_t i = 0; i < ROWS; ++i) v[i] = int32_t(i * 7), other[i] = int32_t(i ^ 0x5555u);
            for (uint32_t i = 0; i < 2 * ROWS; ++i) pair[i] = int32_t(i * 5);
            big.create_rows(cell, ROWS);
            big.set_rows(cell, 0, "v", v);
            big.set_rows(cell, 0, "pair", pair);
            const auto g = big.finish();
            CHECK(g->ok());
            GameSim c(*g, o);
            c.begin_tick();
            c.write_field(cell, "v", 0, other);  // for the tick after this one
            c.end_tick();
            for (int32_t& x : v) ++x;
            for (uint32_t i = 0; i < ROWS; ++i) ++pair[2 * i];
            CHECK(c.read_field(cell, "v") == v && c.read_field(cell, "pair") == pair);
            const auto some = c.read_field(cell, "pair", 100001, 2000000);
            CHECK(some == std::vector<int32_t>(pair.begin() + 2 * 100001, pair.begin() + 2 * 2100001));
            c.tick();
            for (int32_t& x : other) ++x;
            for (uint32_t i = 0; i < ROWS; ++i) ++pair[2 * i];
            CHECK(c.read_field(cell, "v") == other);
            const std::vector<uint8_t> bytes = c.save();
            c.tick();
            c.load(bytes);
            CHECK(c.read_field(cell, "v") == other && c.read_field(cell, "pair") == pair && c.save() == bytes);
        }

        // ---- waits that spin first: the same ticks, whether the spin sees them done or gives up
        for (uint32_t us : {1u, 1000000u}) {
            o.spin_us = us;
            GameSim c(*w.game, o);
            for (uint32_t k = 0; k < TICKS; ++k) {
                commands(c, w, k);
                if (k % 2 == 0) c.tick();
                else c.begin_tick(), c.end_tick();
            }
            c.begin_tick();
            CHECK(c.read_field(w.town, "pop", 0, 1).size() == 1);  // collects it
            c.move_to_device(d.index);
            c.tick(), c.tick();
            CHECK(c.ticks() == TICKS + 3 && state_hash(c) == state_hash(b));
        }
    }
    CHECK(!hashes.empty());
    for (uint64_t h : hashes) CHECK(h == hashes.front());

    if (failures) std::printf("%d failure(s)\n", failures);
    else std::printf("ticks that do not block: ok\n");
    return failures ? 1 : 0;
}
