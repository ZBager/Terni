// SPDX-License-Identifier: LGPL-2.1-only WITH AdditionRef-Terni-linking-exception
// Copyright (C) 2026 Rafał Zając
// Data-driven game loading: error reporting, value conversion, rule compile errors.
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <span>
#include <string>
#include <vector>

#include "terni/fixed.hpp"
#include "terni/game.hpp"

using namespace terni;

static int failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            ++failures;                                                   \
        }                                                                 \
    } while (0)

#ifdef __SIZEOF_INT128__
// The __int128 version parse_value had before it became portable: the reference the
// portable one must match exactly (GCC and Clang only).
__extension__ typedef __int128 i128;
static bool reference_parse_value(const std::string& text, FieldType type, int64_t& out) {
    if (type == FieldType::Ref) return false;
    if (text == "yes" || text == "no") {
        if (type == FieldType::Quantity || type == FieldType::Rate) return false;
        out = text == "yes" ? 1 : 0;
        return true;
    }
    size_t i = 0;
    bool neg = false;
    if (i < text.size() && (text[i] == '-' || text[i] == '+')) neg = text[i++] == '-';
    i128 mant = 0, scale = 1;
    bool dot = false;
    int digits = 0;
    for (; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '.' && !dot) {
            dot = true;
            continue;
        }
        if (c < '0' || c > '9') return false;
        if (++digits > 30) return false;
        mant = mant * 10 + (c - '0');
        if (dot) scale *= 10;
    }
    if (digits == 0) return false;
    const int frac_bits = type == FieldType::Quantity ? fx::QF : type == FieldType::Rate ? fx::RF : 0;
    if (frac_bits == 0 && scale != 1) return false;
    i128 raw = (mant << frac_bits) / scale;
    if (neg) raw = -raw;
    if (type == FieldType::Count && raw < 0) return false;
    const i128 lo = type == FieldType::Money64 ? i128(INT64_MIN) : i128(INT32_MIN);
    const i128 hi = type == FieldType::Money64 ? i128(INT64_MAX)
                    : type == FieldType::Count ? i128(UINT32_MAX)
                                               : i128(INT32_MAX);
    if (raw < lo || raw > hi) return false;
    out = static_cast<int64_t>(raw);
    return true;
}

static void compare_with_reference() {
    std::vector<std::string> inputs = {
        "", "-", "+", ".", "-.", "0", "-0", "+0", "0.", ".5", "-.5", "1.2.3", "1e5", "yes", "no", " 1", "1 ",
        "2147483647", "2147483648", "-2147483648", "-2147483649", "4294967295", "4294967296",
        "9223372036854775807", "9223372036854775808", "-9223372036854775808", "-9223372036854775809",
        "8388607.99609375", "8388607.996094", "8388608", "-8388608", "-8388608.00390625",
        "32767.9999847412109375", "32767.99999", "32768", "-32768", "-32768.0000152587890625",
        "0.000015258789", "0.0000152587890625", "-0.0000152587890625", "0.00390625", "-0.0039",
        "999999999999999999999999999999", "9999999999999999999999999999999",
        "0.00000000000000000000000000001", "-0.00000000000000000000000000001",
        "000000000000000000000000000001", "35184372088832", "18446744073709551616",
    };
    uint64_t state = 0x9e3779b97f4a7c15ULL;
    const auto next = [&] {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        return uint32_t(state >> 33);
    };
    for (int n = 0; n < 200000; ++n) {
        std::string s;
        if (next() % 4 == 0) s += next() % 2 ? '-' : '+';
        const uint32_t len = 1 + next() % 32, dot = next() % (len + 4);
        for (uint32_t k = 0; k < len; ++k) {
            if (k == dot) s += '.';
            s += char('0' + (next() % 3 == 0 ? next() % 2 * 9 : next() % 10));  // many 0s and 9s
        }
        inputs.push_back(std::move(s));
    }
    int mismatches = 0;
    for (const auto& s : inputs)
        for (FieldType t : {FieldType::Quantity, FieldType::Rate, FieldType::Agg, FieldType::Int, FieldType::Count,
                            FieldType::Ref, FieldType::Money64}) {
            int64_t a = 0x5a5a, b = 0x5a5a;
            const bool ok_a = parse_value(s, t, a), ok_b = reference_parse_value(s, t, b);
            if (ok_a != ok_b || (ok_a && a != b)) {
                if (++mismatches <= 10)
                    std::printf("  parse_value(\"%s\", type %d): %d %lld, reference %d %lld\n", s.c_str(), int(t),
                                int(ok_a), (long long)a, int(ok_b), (long long)b);
            }
        }
    CHECK(mismatches == 0);
}
#endif

static bool has_error(const Game& g, const std::string& text) {
    for (const auto& e : g.errors)
        if (e.text().find(text) != std::string::npos) return true;
    std::printf("  missing expected error: %s\n", text.c_str());
    return false;
}

static int warnings_with(const Game& g, const std::string& text) {
    int n = 0;
    for (const auto& w : g.warnings) n += w.text().find(text) != std::string::npos;
    return n;
}

int main() {
    {  // exact decimal -> fixed point, no floats involved
        int64_t v = 0;
        CHECK(parse_value("0.1", FieldType::Rate, v) && v == 6553);
        CHECK(parse_value("-1.5", FieldType::Quantity, v) && v == -384);
        CHECK(parse_value("2500.5", FieldType::Quantity, v) && v == fx::qty(25005, 10));
        CHECK(parse_value("3000000000", FieldType::Money64, v) && v == 3000000000LL);
        CHECK(parse_value("yes", FieldType::Int, v) && v == 1);
        CHECK(!parse_value("0.5", FieldType::Agg, v));        // integers only
        CHECK(!parse_value("1e5", FieldType::Rate, v));       // no float syntax
        CHECK(!parse_value("40000", FieldType::Rate, v));     // out of Q16.16 range
        CHECK(!parse_value("-1", FieldType::Count, v));
        CHECK(parse_value("-0", FieldType::Count, v) && v == 0);
        CHECK(parse_value("-9223372036854775808", FieldType::Money64, v) && v == INT64_MIN);
        CHECK(!parse_value("9223372036854775808", FieldType::Money64, v));
        CHECK(parse_value("-2147483648", FieldType::Int, v) && v == INT32_MIN);
        CHECK(parse_value("4294967295", FieldType::Count, v) && v == UINT32_MAX);
        CHECK(parse_value("0.00000000000000000000000000001", FieldType::Rate, v) && v == 0);
        CHECK(!parse_value("9999999999999999999999999999999", FieldType::Money64, v));  // 31 digits
#ifdef __SIZEOF_INT128__
        compare_with_reference();
#endif
    }
    {  // every kind of mistake is reported with file:line
        auto g = load_game(TERNI_TEST_DATA "/bad_game");
        CHECK(!g->ok());
        CHECK(has_error(*g, "schema/entities.txt:8: unknown field type 'flotsam'"));
        CHECK(has_error(*g, "schema/entities.txt:10: field 'pop' defined twice"));
        CHECK(has_error(*g, "schema/entities.txt:11: reference to unknown entity 'sector'"));
        CHECK(has_error(*g, "schema/entities.txt:13: entity 'nocap' needs `capacity = N`"));
        CHECK(has_error(*g, "common/defines.txt:1: invalid value 'abc' for define 'growth'"));
        CHECK(has_error(*g, "common/defines.txt:2: 'speed' is not declared in schema `defines`"));
        CHECK(has_error(*g, "history/all.txt:1: invalid value '12.5' for field 'gold'"));
        CHECK(has_error(*g, "history/all.txt:2: duplicate id 'ROM'"));
        CHECK(has_error(*g, "history/all.txt:3: unknown empire id 'XXX'"));
        CHECK(has_error(*g, "history/all.txt:4: 'planet' has no field 'weight'"));
        CHECK(has_error(*g, "history/all.txt:5: more 'planet' entities than capacity 2"));
        CHECK(has_error(*g, "history/all.txt:6: unknown entity type 'moon'"));
        CHECK(has_error(*g, "rules/stages.txt:1: stage 'grow': unknown for_each entity 'asteroid'"));
        CHECK(has_error(*g, "rules/stages.txt:1: missing rule source rules/grow.glsl"));
        CHECK(has_error(*g, "rules/stages.txt:2: clear: unknown field 'planet.nothing'"));
        CHECK(has_error(*g, "schema/entities.txt:20: modifier key 'tax': unknown applies_to entity 'galaxy'"));
        CHECK(has_error(*g, "schema/entities.txt:21: modifier key 'pop_bonus': inherit field 'pop' is not a ref field of 'planet'"));
        CHECK(has_error(*g, "common/modifiers/m.txt:1: unknown modifier key 'nonexistent'"));
        CHECK(has_error(*g, "common/modifiers/m.txt:1: invalid value 'abc' for modifier key 'pop_bonus'"));
        CHECK(has_error(*g, "history/all.txt:7: unknown modifier 'nope'"));
        CHECK(warnings_with(*g, "has no value") == 0);  // 'growth = abc' is an error, not also a warning
    }
    {  // a column too large for any GPU buffer is an error with a line, and is never allocated
        auto g = load_game(TERNI_TEST_DATA "/too_large");
        const std::string file = "schema/world.txt:";
        CHECK(g->errors.size() == 5);  // and none for the starting values
        CHECK(has_error(*g, file + "2: field 'x': capacity 4294967295 with size 4294967295 is too large: "
                                   "one field can have at most 1073741823 int values (4 GiB) over all rows"));
        CHECK(has_error(*g, file + "6: field 'many': capacity 2 with size 536870912 is too large"));
        CHECK(has_error(*g, file + "7: field 'gold': capacity 2 with size 268435456 is too large: "
                                   "one field can have at most 536870911 money64 values"));
        CHECK(has_error(*g, file + "8: field 'tiny': capacity 2 with size 4294967295 is too large: "
                                   "one field can have at most 4294967295 int8 values"));
        CHECK(has_error(*g, file + "11: field 'size': capacity 4000000000 is too large"));
        const int town = g->entity_index("town");
        const auto& columns = g->tables.at(size_t(town)).columns;  // still one per field
        CHECK(columns.size() == 5 && columns[1].empty() && columns[2].empty() && columns[3].empty());
        CHECK(columns.size() == 5 && columns[0] == std::vector<int32_t>({7, 0}) &&
              columns[4] == std::vector<int32_t>({9, 3}));

        WorldBuilder b;  // the calls a host makes, on a refused field
        const uint32_t e = b.entity("crowd", 4000000000u);
        b.field(e, "size", FieldType::Int);
        const std::vector<int32_t> words = {1, 2};
        b.set_rows(e, b.create_rows(e, 2), "size", words);
        b.set(e, 0, "size", 1);
        CHECK(b.finish()->errors.size() == 1);
    }
    {  // a define that is never given a value is 0, with a warning
        WorldBuilder b;
        b.define("given", FieldType::Rate);
        b.define("forgotten", FieldType::Int, {"schema/x.txt", 4});
        b.set_define("given", fx::rate(1, 2));
        auto g = b.finish();
        CHECK(g->ok() && g->define("forgotten") == 0);
        CHECK(warnings_with(*g, "schema/x.txt:4: define 'forgotten' has no value, so it is 0") == 1);
        CHECK(warnings_with(*g, "'given'") == 0);

        namespace fs = std::filesystem;  // the same from a data folder, at the schema line
        const fs::path root = fs::path(TERNI_TEST_BINARY_DIR) / "define_without_value";
        fs::remove_all(root);
        fs::create_directories(root / "schema");
        fs::create_directories(root / "common");
        std::ofstream(root / "schema" / "entities.txt") << "town = { capacity = 4 pop = int }\n"
                                                           "defines = {\n    tax = rate\n    levy = int\n}\n";
        std::ofstream(root / "common" / "defines.txt") << "tax = 0.1\n";
        auto loaded = load_game(root.string());
        CHECK(loaded->ok());
        CHECK(warnings_with(*loaded, "schema/entities.txt:4: define 'levy' has no value, so it is 0") == 1);
        CHECK(warnings_with(*loaded, "'tax'") == 0);
    }
    {  // GLSL errors in rules point at the rule file and line
        auto g = load_game(TERNI_TEST_DATA "/bad_rule");
        CHECK(g->ok());
        std::string message;
        try {
            GameSim sim(*g, 0);
        } catch (const std::exception& e) {
            message = e.what();
        }
        CHECK(message.find("rules/broken.glsl:3") != std::string::npos);
        CHECK(message.find("undefined_thing") != std::string::npos);
        if (failures) std::printf("  compile message was: %s\n", message.c_str());
    }
    {  // names that would not compile are errors at the later declaration, and only those are
        struct Case {
            const char* schema;
            const char* error;   // null: the game loads and compiles
            bool built = false;  // the compiler refuses it too (not checked where glslang crashes on it)
        };
        const Case cases[] = {
            // two fields, one array, whatever their types
            {"a = { capacity = 4\n b_c = int }\na_b = { capacity = 4\n c = int }", ":4: field 'a_b.c': rules already have a_b_c, from field 'a.b_c'", true},
            {"a = { capacity = 4\n b_c = int8 }\na_b = { capacity = 4\n c = int8 }", ":4: field 'a_b.c': rules already have a_b_c, from field 'a.b_c'", true},
            {"a = { capacity = 4\n b = int\n b_buf = int }", ":3: field 'a.b_buf': rules already have a_b_buf, from field 'a.b'", true},
            {"a = { capacity = 4\n b_buf = int8\n b = int }", ":3: field 'a.b': rules already have a_b_buf, from field 'a.b_buf'"},
            // upper-case names
            {"town = { capacity = 4 }\nTown = { capacity = 4 }", ":2: entity 'Town': rules already have TOWN_CAPACITY, from entity 'town'", true},
            {"a = { capacity = 4 }\na_group = { capacity = 4 }", ":2: entity 'a_group': rules already have FOR_EACH_A_GROUP, from entity 'a'", true},
            {"a = { capacity = 4\n b = { type = int size = 2 }\n B = { type = int size = 2 } }", ":3: field 'a.B': rules already have A_B_SIZE, from field 'a.b'", true},
            {"T = { capacity = 4\n B_SIZE = int8\n b = { type = int size = 2 } }", ":3: field 'T.b': rules already have T_B_SIZE, from field 'T.B_SIZE'", true},
            {"a = { capacity = 4\n b = int\n B = int }", nullptr},
            // dynamic entity types and modifier keys
            {"a = { capacity = 4\n b_alive = int }\na_b = { capacity = 4 dynamic = yes }", ":3: entity 'a_b': rules already have a_b_alive, from field 'a.b_alive'", true},
            {"a = { capacity = 4 dynamic = yes\n generation = int }", ":2: field 'generation' of dynamic entity 'a': rules already have a_generation, from entity 'a'", true},
            {"a = { capacity = 4\n alive = int }", nullptr},
            {"a = { capacity = 4\n mod_k = int }\nmodifier_keys = {\n k = { applies_to = a type = int } }", ":4: modifier key 'k': rules already have a_mod_k, from field 'a.mod_k'", true},
            {"p = { capacity = 4\n modown_k = int }\na = { capacity = 4\n up = ref:p }\nmodifier_keys = {\n k = { applies_to = a type = int inherit = up } }", ":6: modifier key 'k': rules already have p_modown_k, from field 'p.modown_k'", true},
            // Terni's GLSL library: an array may share a function's name, but not a constant's
            {"FX = { capacity = 4\n ONE = int }", ":2: field 'FX.ONE': rules already have FX_ONE, from Terni's GLSL library", true},
            {"qty = { capacity = 4\n from_count = int8 }", ":2: field 'qty.from_count': rules already have qty_from_count, from Terni's GLSL library", true},
            {"FOR = { capacity = 4\n EACH = int8 }", ":2: field 'FOR.EACH': rules already have FOR_EACH, from Terni's GLSL library", true},
            {"FOR = { capacity = 4\n EACH = int }\nfx = { capacity = 4\n mul = int\n min = int8 }\nqty = { capacity = 4\n from_count = int }", nullptr},
            {"word = { capacity = 4\n base = count }\nx = { capacity = 4 dynamic = yes\n spawn = { from = word count = base } }", ":2: field 'word.base': spawn lines can't use a field that rules get as word_base", true},
            {"word = { capacity = 4\n base = count }\nx = { capacity = 4 dynamic = yes }", nullptr},
            // reserved words, only where they stand alone
            {"defines = {\n rate = int\n float = int }", ":3: define 'float': GLSL reserves this name", true},
            {"defines = {\n filter = int }", ":2: define 'filter': GLSL reserves this name", true},
            {"defines = {\n int8_t = int }\na = { capacity = 4\n b = int8 }", ":2: define 'int8_t': GLSL reserves this name", true},
            {"defines = {\n int8_t = int\n packed = int\n FOR_EACH = int\n fx_mul = int\n a_b = int }\na = { capacity = 4\n b = int }", nullptr},
            {"gl = { capacity = 4 }", ":1: entity 'gl': rules would get gl_count, and GLSL reserves names that start with gl_", true},
            {"atomic = { capacity = 4\n uint = int }", ":2: field 'atomic.uint': rules would get atomic_uint, a name that GLSL reserves", true},
            {"float = { capacity = 4\n int = int\n buffer = int8 }\nmodifier_keys = { for = { applies_to = float type = int } }", nullptr},
        };
        namespace fs = std::filesystem;
        const fs::path root = fs::path(TERNI_TEST_BINARY_DIR) / "generated_names", cache = root / "cache";
        for (const Case& c : cases) {
            fs::remove_all(root);
            fs::create_directories(root / "schema");
            std::ofstream(root / "schema" / "s.txt") << c.schema << "\n";
            auto g = load_game(root.string());
            const bool loads = g->ok();
            if (c.error) CHECK(g->errors.size() == 1 && has_error(*g, std::string("schema/s.txt") + c.error));
            else CHECK(loads);
            if (c.error && !c.built) continue;
            g->errors.clear();
            std::string message;
            try {
                compile_rules(*g, cache.string());
            } catch (const std::exception& e) {
                message = e.what();
            }
            const bool agrees = message.empty() == (c.error == nullptr);
            CHECK(agrees);
            if (!agrees || loads != (c.error == nullptr)) std::printf("  schema:\n%s\n  %s\n", c.schema, message.c_str());
        }
    }
    {  // define values must fit their 32-bit type (code-built worlds skip the loader's checks)
        WorldBuilder b;
        b.define("chance", FieldType::Rate);
        b.define("slots", FieldType::Count);
        b.set_define("chance", int64_t(INT32_MAX) + 1);
        b.set_define("slots", -1);
        b.set_define("slots", int64_t(UINT32_MAX));
        auto g = b.finish();
        CHECK(g->errors.size() == 2 && g->errors[0].message.find("'chance'") != std::string::npos);
        CHECK(g->define("chance") == 0 && uint32_t(g->define("slots")) == UINT32_MAX);
    }
    {  // the example game loads cleanly
        auto g = load_game(TERNI_SOURCE_DIR "/examples/mini_galaxy");
        for (const auto& e : g->errors) std::printf("  %s\n", e.text().c_str());
        CHECK(g->ok());
        CHECK(g->tables.size() == 2 && g->tables[1].count == 5);
        CHECK(g->modifier_keys.size() == 2 && g->bundles.size() == 2 && g->initial_modifiers.size() == 2);
        CHECK(g->modifier_capacity == 1024);

        int64_t growth = 0;  // defines by name: the raw word rules read as D.<name>
        CHECK(parse_value("0.02", FieldType::Rate, growth));
        CHECK(g->define("growth_rate") == growth && growth == 1310);
        CHECK(g->define_index("tax_rate") == 1 && g->define_index("no_such_define") == -1);
        bool threw = false;
        try {
            (void)g->define("no_such_define");
        } catch (const std::invalid_argument& e) {
            threw = std::string(e.what()).find("no_such_define") != std::string::npos;
        }
        CHECK(threw);
    }
    // ---- a mod on top of a game: its files replace the game's of the same path, new ones add
    {
        const std::string base = TERNI_SOURCE_DIR "/examples/mini_galaxy", mod = TERNI_TEST_DATA "/galaxy_mods/good_mod";
        const auto alone = load_game(base);
        const auto modded = load_game(std::vector<std::string>{base, mod});
        for (const auto& e : modded->errors) std::printf("  %s\n", e.text().c_str());
        CHECK(modded->ok() && modded->warnings.empty());
        int64_t growth = 0;
        CHECK(parse_value("0.03", FieldType::Rate, growth) && modded->define("growth_rate") == growth);  // defines replaced
        CHECK(modded->bundle_index("festival") >= 0 && modded->bundle_index("good_harvest") >= 0);  // a file added
        CHECK(modded->stages.size() == 3 && modded->stages[0].source.find("stability") != std::string::npos);
        CHECK(modded->stages[0].source_file == "good_mod/rules/planet_growth.glsl");
        CHECK(modded->stages[1].source_file == "mini_galaxy/rules/empire_income.glsl");
        CHECK(alone->stages[0].source_file == "rules/planet_growth.glsl");
        CHECK(game_checksum(*modded) != game_checksum(*alone));
        // two string literals in braces pick the list, not std::string's iterator-pair constructor
        const auto braced = load_game({TERNI_SOURCE_DIR "/examples/mini_galaxy", TERNI_TEST_DATA "/galaxy_mods/good_mod"});
        CHECK(game_checksum(*braced) == game_checksum(*modded));
        // the same file of a broken mod is named with the mod's folder
        const auto broken = load_game(std::vector<std::string>{base, TERNI_TEST_DATA "/galaxy_mods/broken_mod"});
        CHECK(!broken->warnings.empty() &&
              broken->warnings[0].where.file == "broken_mod/rules/planet_growth.glsl" && broken->warnings[0].where.line == 5);
        bool thrown = false;
        try {
            load_game(std::vector<std::string>{});
        } catch (const std::invalid_argument&) {
            thrown = true;
        }
        CHECK(thrown);
    }

    // a starting state in bulk: the same tables as value by value
    {
        auto world = [](WorldBuilder& b) {
            const uint32_t town = b.entity("town", 100);
            b.field(town, "pop", FieldType::Quantity, "", 1, 256);
            b.field(town, "stock", FieldType::Int, "", 3, -1);
            b.field(town, "money", FieldType::Money64, "", 2, -5);
            b.create(town, "first");
            return town;
        };
        WorldBuilder one, bulk;
        const uint32_t town = world(one);
        CHECK(world(bulk) == town);
        std::vector<int32_t> pop, stock, money;
        for (uint32_t i = 0; i < 40; ++i) {
            const uint32_t row = one.create(town);
            one.set(town, row, "pop", i * 256);
            pop.push_back(int32_t(i * 256));
            for (uint32_t k = 0; k < 3; ++k) {
                one.set(town, row, "stock", int64_t(i) - k, k);
                stock.push_back(int32_t(i) - int32_t(k));
            }
            for (uint32_t k = 0; k < 2; ++k) {
                const int64_t v = -(int64_t(i + k) << 33) + 7;
                one.set(town, row, "money", v, k);
                money.push_back(int32_t(uint32_t(uint64_t(v))));
                money.push_back(int32_t(uint32_t(uint64_t(v) >> 32)));
            }
        }
        const uint32_t first = bulk.create_rows(town, 40);
        CHECK(first == 1);
        bulk.set_rows(town, first, "pop", pop);
        bulk.set_rows(town, first, "stock", stock);
        bulk.set_rows(town, first, "money", std::span<const int32_t>(money).first(80));
        bulk.set_rows(town, first + 20, "money", std::span<const int32_t>(money).subspan(80));
        CHECK(one.game().tables[town].columns == bulk.game().tables[town].columns);
        CHECK(one.game().tables[town].count == bulk.game().tables[town].count);
        // up to the capacity, and nothing at all
        CHECK(bulk.create_rows(town, 0) == 41 && bulk.create_rows(town, 59) == 41 && bulk.game().tables[town].count == 100);
        bulk.set_rows(town, 99, "pop", std::vector<int32_t>{1});
        bulk.set_rows(town, 100, "pop", {});
        CHECK(bulk.game().ok());
        // what does not fit is an error and changes nothing
        const auto before = bulk.game().tables[town].columns;
        bulk.set_rows(town, bulk.create_rows(town, 1), "pop", pop);  // the failed rows are skipped
        CHECK(bulk.game().errors.size() == 1 && has_error(bulk.game(), "more 'town' entities than capacity 100"));
        CHECK(bulk.create_rows(town, 0xFFFFFFFFu) == 0xFFFFFFFFu);
        bulk.set_rows(town, 0, "size", pop);
        CHECK(has_error(bulk.game(), "'town' has no field 'size'"));
        bulk.set_rows(town, 0, "stock", std::span<const int32_t>(stock).first(4));
        CHECK(has_error(bulk.game(), "4 words are not whole rows of field 'stock' (3 words per row)"));
        bulk.set_rows(town, 61, "pop", pop);
        bulk.set_rows(town, 0xFFFFFFFEu, "pop", pop);
        CHECK(has_error(bulk.game(), "rows out of range for field 'pop'") && bulk.game().errors.size() == 6);
        CHECK(bulk.game().tables[town].columns == before && bulk.game().tables[town].count == 100);
    }

    // values and defaults: what fits a field's type is stored as it is, anything else is an error
    {
        struct Case {
            FieldType type;
            std::vector<int64_t> good, bad;
        };
        const int64_t none = NO_ROW, past = int64_t(1) << 32;
        const std::vector<int64_t> int_good{INT32_MIN, -1, 0, INT32_MAX};
        const std::vector<int64_t> int_bad{int64_t(INT32_MIN) - 1, int64_t(INT32_MAX) + 1, none, 5000000000, INT64_MIN, INT64_MAX};
        const Case cases[] = {
            {FieldType::Int, int_good, int_bad},
            {FieldType::Quantity, int_good, int_bad},
            {FieldType::Rate, int_good, int_bad},
            {FieldType::Agg, int_good, int_bad},
            {FieldType::Count, {0, past / 2, past - 1}, {-1, INT32_MIN, past, INT64_MIN, INT64_MAX}},
            {FieldType::Ref, {0, past - 2, none, -1}, {-2, INT32_MIN, past, INT64_MIN, INT64_MAX}},  // two ways to say no row
            {FieldType::Money64, {INT64_MIN, -1, 0, none, past, INT64_MAX}, {}},
        };
        for (const Case& c : cases) {
            const std::string to = c.type == FieldType::Ref ? "town" : "", name = type_name(c.type);
            auto stored = [](WorldBuilder& b, size_t column) {
                const auto& words = b.game().tables[0].columns[column];
                const uint64_t high = words.size() > 1 ? uint32_t(words[1]) : 0;
                return high << 32 | uint32_t(words[0]);
            };
            for (const int64_t raw : c.good) {
                const uint64_t want = c.type == FieldType::Money64 ? uint64_t(raw) : uint64_t(uint32_t(raw));
                WorldBuilder b;
                const uint32_t town = b.entity("town", 1);
                b.field(town, "v", c.type, to);
                b.field(town, "d", c.type, to, 1, raw);
                b.set(town, b.create(town), "v", raw);
                CHECK(b.game().ok() && stored(b, 0) == want && stored(b, 1) == want);
            }
            for (const int64_t raw : c.bad) {
                WorldBuilder b;
                const uint32_t town = b.entity("town", 1);
                b.field(town, "v", c.type, to, 1, 7);
                b.field(town, "d", c.type, to, 1, raw);
                b.set(town, b.create(town), "v", raw);
                const std::string misfit = std::to_string(raw) + " does not fit " + name + " (";
                CHECK(has_error(b.game(), "field 'd': default " + misfit));
                CHECK(has_error(b.game(), "field 'v': " + misfit));
                CHECK(b.game().errors.size() == 2 && stored(b, 0) == 7 && stored(b, 1) == 0);  // refused: nothing changes
            }
        }
        WorldBuilder b;
        const uint32_t town = b.entity("town", 1);
        b.field(town, "pop", FieldType::Int);
        b.set(town, b.create(town), "pop", 5000000000);
        CHECK(has_error(*b.finish(), "field 'pop': 5000000000 does not fit int (-2147483648 to 2147483647)"));
    }

    std::printf("test_game: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
