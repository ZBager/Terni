// SPDX-License-Identifier: LGPL-2.1-only WITH AdditionRef-Terni-linking-exception
// Copyright (C) 2026 Rafał Zając
// WorldBuilder: describing a world in code. All validation lives here, so worlds
// built in code and worlds loaded from data folders get the same checks.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

#include "terni/game.hpp"
#include "order_lint.hpp"
#include "small_fields.hpp"

namespace terni {

std::string GameDiagnostic::text() const {
    return where.file + ":" + std::to_string(where.line) + ": " + message;
}

const FieldDef* EntityDef::field(const std::string& n) const {
    const int i = field_index(n);
    return i < 0 ? nullptr : &fields[size_t(i)];
}

int EntityDef::field_index(const std::string& n) const {
    for (size_t i = 0; i < fields.size(); ++i)
        if (fields[i].name == n) return int(i);
    return -1;
}

const EntityDef* Game::entity(const std::string& n) const {
    const int i = entity_index(n);
    return i < 0 ? nullptr : &entities[size_t(i)];
}

int Game::entity_index(const std::string& n) const {
    for (size_t i = 0; i < entities.size(); ++i)
        if (entities[i].name == n) return int(i);
    return -1;
}

int Game::modifier_key_index(const std::string& n) const {
    for (size_t i = 0; i < modifier_keys.size(); ++i)
        if (modifier_keys[i].name == n) return int(i);
    return -1;
}

int Game::bundle_index(const std::string& n) const {
    for (size_t i = 0; i < bundles.size(); ++i)
        if (bundles[i].name == n) return int(i);
    return -1;
}

int Game::define_index(const std::string& n) const {
    for (size_t i = 0; i < defines.size(); ++i)
        if (defines[i].name == n) return int(i);
    return -1;
}

int32_t Game::define(const std::string& n) const {
    const int i = define_index(n);
    if (i < 0) throw std::invalid_argument("define: the game declares no define '" + n + "'");
    return define_values.at(size_t(i));
}

const char* type_name(FieldType t) {
    switch (t) {
        case FieldType::Quantity: return "quantity";
        case FieldType::Rate: return "rate";
        case FieldType::Agg: return "agg";
        case FieldType::Int: return "int";
        case FieldType::Count: return "count";
        case FieldType::Ref: return "ref";
        case FieldType::Money64: return "money64";
        case FieldType::Int8: return "int8";
        case FieldType::Int16: return "int16";
        case FieldType::Count8: return "count8";
        case FieldType::Count16: return "count16";
        case FieldType::Ref8: return "ref8";
        case FieldType::Ref16: return "ref16";
    }
    return "?";
}

std::string detail::misfit_text(FieldType t, int64_t raw) {
    const int64_t values = int64_t(1) << std::min(field_bits(t), 32u);
    std::string range;
    switch (base_type(t)) {
        case FieldType::Count: range = "0 to " + std::to_string(values - 1); break;
        case FieldType::Ref: range = "rows 0 to " + std::to_string(values - 2) + ", or none"; break;
        default: range = std::to_string(-values / 2) + " to " + std::to_string(values / 2 - 1);
    }
    return std::to_string(raw) + " does not fit " + type_name(t) + " (" + range + ")";
}

bool Game::small_fields() const {
    for (const auto& e : entities)
        for (const auto& f : e.fields)
            if (is_small(f.type)) return true;
    return false;
}

namespace {

// Rows a ref field can refer to.
uint64_t most_rows(FieldType ref) { return field_bits(ref) < 32 ? (uint64_t(1) << field_bits(ref)) - 1 : UINT32_MAX; }

// A dynamic type's capacity stays under this, so that the spawn stages' sums fit in 32
// bits: they add up to 256 numbers of at most the capacity (spawn_stage_sources).
constexpr uint32_t DYNAMIC_ROWS_LIMIT = 1u << 24;
constexpr const char* DYNAMIC_ROWS_TEXT = "capacity must be under 16,777,216";

// ASCII letters only, whatever the process locale: these names become GLSL identifiers
// (std::isalpha would accept accented letters under some single-byte locales).
bool ascii_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

bool valid_identifier(const std::string& s) {
    if (s.empty() || !(ascii_letter(s[0]) || s[0] == '_')) return false;
    for (char c : s)
        if (!(ascii_letter(c) || (c >= '0' && c <= '9') || c == '_')) return false;
    return s.rfind("gl_", 0) != 0 && s.rfind("terni", 0) != 0;
}

void set_raw(std::vector<int32_t>& col, const FieldDef& f, size_t index, int64_t raw) {
    if (f.type == FieldType::Money64) {
        col[index * 2] = static_cast<int32_t>(static_cast<uint64_t>(raw));
        col[index * 2 + 1] = static_cast<int32_t>(static_cast<uint64_t>(raw) >> 32);
    } else {
        col[index] = static_cast<int32_t>(static_cast<uint32_t>(raw));
    }
}

// Gives a column `values` values in all; the new ones are the field's default.
void grow(std::vector<int32_t>& col, const FieldDef& f, size_t values) {
    const int32_t low = static_cast<int32_t>(static_cast<uint32_t>(static_cast<uint64_t>(f.default_raw)));
    const size_t old = col.size() / f.words();
    col.resize(values * f.words(), low);  // what set_raw() gives a one-word value, and both words of 0
    if (f.words() == 2 && f.default_raw != 0)
        for (size_t v = old; v < values; ++v) set_raw(col, f, v, f.default_raw);
}

// Values of a type that fit the largest storage buffer Vulkan can describe: its limit
// maxStorageBufferRange has 32 bits. A device may allow less, which is checked when a GameSim starts.
uint64_t most_values(FieldType t) { return uint64_t(UINT32_MAX) * 8 / field_bits(t); }

constexpr uint32_t SKIPPED_ROW = 0xFFFFFFFFu;

// Words that cannot name a define or a buffer in a stage: GLSL's keywords, its reserved
// words and the compiler's macros. Only those that do not compile, so that no working game
// is refused: GLSL reserves `packed` too, but the compiler takes it as a name.
const char* const GLSL_WORDS =
    " active asm atomic_uint attribute bool break buffer bvec2 bvec3 bvec4 case cast centroid class coherent"
    " common const continue default devicecoherent discard dmat2 dmat2x2 dmat2x3 dmat2x4 dmat3 dmat3x2 dmat3x3"
    " dmat3x4 dmat4 dmat4x2 dmat4x3 dmat4x4 do double dvec2 dvec3 dvec4 else enum extern external false __FILE__"
    " filter fixed flat float for fvec2 fvec3 fvec4 GL_core_profile goto half highp hvec2 hvec3 hvec4 if iimage1D"
    " iimage1DArray iimage2D iimage2DArray iimage2DMS iimage2DMSArray iimage2DRect iimage3D iimageBuffer"
    " iimageCube iimageCubeArray image1D image1DArray image2D image2DArray image2DMS image2DMSArray image2DRect"
    " image3D imageBuffer imageCube imageCubeArray in inline inout input int interface invariant isampler1D"
    " isampler1DArray isampler2D isampler2DArray isampler2DMS isampler2DMSArray isampler2DRect isampler3D"
    " isamplerBuffer isamplerCube isamplerCubeArray isubpassInput isubpassInputMS itexture1D itexture1DArray"
    " itexture2D itexture2DArray itexture2DMS itexture2DMSArray itexture3D itextureBuffer itextureCube"
    " itextureCubeArray ivec2 ivec3 ivec4 layout __LINE__ long lowp mat2 mat2x2 mat2x3 mat2x4 mat3 mat3x2 mat3x3"
    " mat3x4 mat4 mat4x2 mat4x3 mat4x4 mediump namespace noinline nonprivate noperspective out output partition"
    " patch precise precision public queuefamilycoherent readonly resource restrict return sample sampler"
    " sampler1D sampler1DArray sampler1DArrayShadow sampler1DShadow sampler2D sampler2DArray sampler2DArrayShadow"
    " sampler2DMS sampler2DMSArray sampler2DRect sampler2DRectShadow sampler2DShadow sampler3D sampler3DRect"
    " samplerBuffer samplerCube samplerCubeArray samplerCubeArrayShadow samplerCubeShadow samplerShadow"
    " shadercallcoherent shared short sizeof smooth static struct subgroupcoherent subpassInput subpassInputMS"
    " subroutine superp switch template texture1D texture1DArray texture2D texture2DArray texture2DMS"
    " texture2DMSArray texture3D textureBuffer textureCube textureCubeArray this true typedef uimage1D"
    " uimage1DArray uimage2D uimage2DArray uimage2DMS uimage2DMSArray uimage2DRect uimage3D uimageBuffer"
    " uimageCube uimageCubeArray uint uniform union unsigned usampler1D usampler1DArray usampler2D usampler2DArray"
    " usampler2DMS usampler2DMSArray usampler2DRect usampler3D usamplerBuffer usamplerCube usamplerCubeArray using"
    " usubpassInput usubpassInputMS utexture1D utexture1DArray utexture2D utexture2DArray utexture2DMS"
    " utexture2DMSArray utexture3D utextureBuffer utextureCube utextureCubeArray uvec2 uvec3 uvec4 varying vec2"
    " vec3 vec4 __VERSION__ void volatile VULKAN while workgroupcoherent writeonly ";
// Types only in games with small fields, whose stages turn on the 8 and 16-bit extensions.
const char* const GLSL_SMALL_WORDS =
    " f16vec2 f16vec3 f16vec4 float16_t i16vec2 i16vec3 i16vec4 i8vec2 i8vec3 i8vec4 int16_t int8_t u16vec2"
    " u16vec3 u16vec4 u8vec2 u8vec3 u8vec4 uint16_t uint8_t ";

bool glsl_word(const std::string& name, bool small_fields) {
    const std::string word = " " + name + " ";
    return std::string_view(GLSL_WORDS).find(word) != std::string_view::npos ||
           (small_fields && std::string_view(GLSL_SMALL_WORDS).find(word) != std::string_view::npos);
}

std::string upper(std::string s) {  // as in the prelude: ASCII only
    for (char& c : s)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return s;
}

// Reports names that load but would not compile: every global name that generate_prelude()
// (game_sim.cpp) makes from the schema, in its order, against the names before it. Keep the
// two in step. Setters of small fields have their own check in finish().
void check_generated_names(Game& g) {
    // Function: takes one uint, as all of these do. Macro: has parameters, so it stands only
    // where a `(` follows. Block: a buffer's own name, <array>_buf.
    enum class Kind { Constant, Array, Function, Block, Macro };
    struct Owner {
        std::string what;
        const Location* where;  // null: Terni's GLSL library
        bool reported = false;
    };
    struct Name {
        Kind kind;
        size_t owner;
    };
    std::vector<Owner> owners{{"Terni's GLSL library", nullptr}};  // then in the order of declaration
    std::unordered_map<std::string, std::vector<Name>> names;

    const auto report = [&](size_t owner, const std::string& message) {  // the first problem of each is enough
        if (!owners[owner].reported) g.errors.push_back({*owners[owner].where, owners[owner].what + ": " + message});
        owners[owner].reported = true;
    };
    const auto clash = [](Kind before, Kind now) {
        if (before == Kind::Macro || now == Kind::Macro)
            return before == now || before == Kind::Function || now == Kind::Function;
        return before != Kind::Function || now != Kind::Array;  // the compiler takes an array after a function
    };
    const auto add = [&](const std::string& name, Kind kind, size_t owner) {
        auto& same = names[name];
        for (const Name& n : same) {
            if (!clash(n.kind, kind)) continue;
            size_t first = std::min(n.owner, owner), later = std::max(n.owner, owner);
            const Location *a = owners[first].where, *b = owners[later].where;
            if (a && b && a->file == b->file && a->line > b->line) std::swap(first, later);
            report(later, "rules already have " + name + ", from " + owners[first].what);
            break;
        }
        same.push_back({kind, owner});
    };
    const auto buffer = [&](const std::string& array, size_t owner) {
        add(array, Kind::Array, owner);
        add(array + "_buf", Kind::Block, owner);
    };

    // of shaders/terni/, what a schema name can clash with: names with a `_` that are no
    // functions, and functions of one uint
    for (const char* n : {"FX_ONE", "TERNI_ORDER_CHECK"}) add(n, Kind::Constant, 0);
    for (const char* n : {"FOR_EACH", "FOR_EACH_GROUP", "DIV_DEFINE"}) add(n, Kind::Macro, 0);
    add("qty_from_count", Kind::Function, 0);

    const bool small = g.small_fields();
    for (const auto& d : g.defines)
        if (glsl_word(d.name, small)) g.errors.push_back({d.where, "define '" + d.name + "': GLSL reserves this name"});

    // names that are invalid or taken twice are reported where they are declared
    std::vector<size_t> entity_owner(g.entities.size(), 0);
    std::vector<std::vector<size_t>> field_owner(g.entities.size());
    for (size_t i = 0; i < g.entities.size(); ++i) {
        const EntityDef& e = g.entities[i];
        field_owner[i].resize(e.fields.size(), 0);
        if (!valid_identifier(e.name) || g.entity_index(e.name) != int(i)) continue;
        entity_owner[i] = owners.size();
        owners.push_back({"entity '" + e.name + "'", &e.where});
        for (size_t f = 0; f < e.fields.size(); ++f) {
            if (!valid_identifier(e.fields[f].name) || e.field_index(e.fields[f].name) != int(f)) continue;
            field_owner[i][f] = owners.size();
            const std::string& name = e.fields[f].name;
            owners.push_back({e.dynamic ? "field '" + name + "' of dynamic entity '" + e.name + "'"
                                        : "field '" + e.name + "." + name + "'",
                              &e.fields[f].where});
        }
    }
    for (size_t i = 0; i < g.entities.size(); ++i) {
        const EntityDef& e = g.entities[i];
        const size_t owner = entity_owner[i];
        if (owner == 0) continue;
        if (e.name == "gl") report(owner, "rules would get gl_count, and GLSL reserves names that start with gl_");
        add(upper(e.name) + "_CAPACITY", Kind::Constant, owner);
        add("FOR_EACH_" + upper(e.name), Kind::Macro, owner);
        add("FOR_EACH_" + upper(e.name) + "_GROUP", Kind::Macro, owner);
        for (size_t f = 0; f < e.fields.size(); ++f) {
            const std::string name = e.name + "_" + e.fields[f].name;
            const size_t field = field_owner[i][f];
            if (field == 0 || e.name == "gl") continue;
            if (glsl_word(name, small)) report(field, "rules would get " + name + ", a name that GLSL reserves");
            if (e.fields[f].size > 1) add(upper(name) + "_SIZE", Kind::Constant, field);
            add(name, is_small(e.fields[f].type) ? Kind::Function : Kind::Array, field);
            add(name + "_buf", Kind::Block, field);
        }
    }
    for (size_t i = 0; i < g.entities.size(); ++i) {
        const EntityDef& e = g.entities[i];
        if (!e.dynamic || entity_owner[i] == 0) continue;
        buffer(e.name + "_alive_bits", entity_owner[i]);
        buffer(e.name + "_generation", entity_owner[i]);
        add(e.name + "_alive", Kind::Function, entity_owner[i]);
        add(e.name + "_destroy", Kind::Function, entity_owner[i]);
        // the built-in spawn stages have a variable of this name where they use these fields
        const auto spawn_uses = [&](size_t entity, int f) {
            if (f < 0 || g.entities[entity].name + "_" + g.entities[entity].fields[size_t(f)].name != "word_base") return;
            if (field_owner[entity][size_t(f)] != 0)
                report(field_owner[entity][size_t(f)], "spawn lines can't use a field that rules get as word_base");
        };
        for (const auto& s : e.spawns) {
            if (s.from_entity >= 0) spawn_uses(size_t(s.from_entity), s.count_index);
            for (const int f : {s.parent_index, s.ordinal_index})  // small fields are written with word_base_set()
                if (f >= 0 && !is_small(e.fields[size_t(f)].type)) spawn_uses(i, f);
        }
    }
    const size_t first_key = owners.size();
    for (const auto& k : g.modifier_keys) owners.push_back({"modifier key '" + k.name + "'", &k.where});
    for (const bool accessors : {false, true})  // every key's totals come before the first accessor
        for (size_t k = 0; k < g.modifier_keys.size(); ++k) {
            const ModifierKeyDef& key = g.modifier_keys[k];
            if (!valid_identifier(key.name) || g.modifier_key_index(key.name) != int(k)) continue;
            const auto level = [&](uint32_t entity) {
                if (entity >= g.entities.size() || entity_owner[entity] == 0) return;
                const std::string& e = g.entities[entity].name;
                if (accessors) add(e + "_mod_" + key.name, Kind::Function, first_key + k);
                else buffer(e + "_modown_" + key.name, first_key + k);
            };
            level(key.entity);
            for (const auto& step : key.inherit_steps) level(step.entity);
        }
}

}  // namespace

void Game::set_capacity(uint32_t entity, uint32_t rows) {
    if (entity >= entities.size()) throw std::out_of_range("set_capacity: no entity type " + std::to_string(entity));
    EntityDef& e = entities[entity];
    EntityTable& t = tables.at(entity);
    if (rows == 0 || rows < t.count)
        throw std::out_of_range("set_capacity: '" + e.name + "' needs room for its " + std::to_string(t.count) +
                                " rows in use, and at least one");
    if (e.dynamic && rows >= DYNAMIC_ROWS_LIMIT)
        throw std::out_of_range("set_capacity: '" + e.name + "' is dynamic: its " + DYNAMIC_ROWS_TEXT);
    for (const auto& other : entities)
        for (const auto& f : other.fields)
            if (f.ref_entity == e.name && rows > most_rows(f.type))
                throw std::out_of_range("set_capacity: '" + other.name + "." + f.name + "' is a " + type_name(f.type) +
                                        ", which can refer to at most " + std::to_string(most_rows(f.type)) + " rows of '" +
                                        e.name + "'");
    for (size_t f = 0; f < e.fields.size(); ++f) {
        const FieldDef& fd = e.fields[f];
        grow(t.columns.at(f), fd, size_t(rows) * fd.size);
    }
    e.capacity = rows;
}

WorldBuilder::WorldBuilder() : game_(std::make_unique<Game>()) {}
WorldBuilder::WorldBuilder(std::string root) : WorldBuilder() { game_->root = std::move(root); }

void WorldBuilder::error(const Location& where, std::string message) {
    game_->errors.push_back({where, std::move(message)});
}

uint32_t WorldBuilder::entity(const std::string& name, uint32_t capacity, Location where) {
    Game& g = *game_;
    if (!valid_identifier(name)) error(where, "invalid entity name '" + name + "'");
    if (g.entity(name)) error(where, "entity '" + name + "' defined twice");
    if (capacity == 0) error(where, "entity '" + name + "' needs `capacity = N`");
    EntityDef e;
    e.name = name;
    e.capacity = capacity;
    e.where = std::move(where);
    g.entities.push_back(std::move(e));
    g.tables.emplace_back();
    return static_cast<uint32_t>(g.entities.size() - 1);
}

void WorldBuilder::field(uint32_t entity, const std::string& name, FieldType type, const std::string& ref_entity,
                         uint32_t size, int64_t default_raw, Location where) {
    Game& g = *game_;
    EntityDef& e = g.entities.at(entity);
    if (!valid_identifier(name)) error(where, "invalid field name '" + name + "'");
    if (e.field(name)) error(where, "field '" + name + "' defined twice");
    if (size == 0) error(where, "size must be a positive integer");
    if (is_small(type) && !fits(type, default_raw)) {
        error(where, "field '" + name + "': default " + detail::misfit_text(type, default_raw));
        default_raw = 0;
    }
    FieldDef f;
    f.name = name;
    f.type = type;
    f.ref_entity = ref_entity;
    f.size = size ? size : 1;
    f.default_raw = default_raw;
    f.where = std::move(where);
    // A refused field keeps its place with an empty column: tables are indexed by field.
    std::vector<int32_t> col;
    const std::string room = "capacity " + std::to_string(e.capacity) +
                             (f.size > 1 ? " with size " + std::to_string(f.size) : std::string());
    if (const uint64_t values = uint64_t(e.capacity) * f.size; values > most_values(type)) {
        error(f.where, "field '" + name + "': " + room + " is too large: one field can have at most " +
                           std::to_string(most_values(type)) + " " + type_name(type) + " values (4 GiB) over all rows");
    } else {
        try {
            grow(col, f, size_t(values));
        } catch (const std::exception&) {  // bad_alloc, or length_error where size_t has 32 bits
            error(f.where, "field '" + name + "': not enough memory for " + room);
        }
    }
    e.fields.push_back(std::move(f));
    g.tables[entity].columns.push_back(std::move(col));
}

void WorldBuilder::entity_dynamic(uint32_t entity, Location where) {
    Game& g = *game_;
    if (entity >= g.entities.size()) return error(where, "dynamic: unknown entity type");
    g.entities[entity].dynamic = true;
}

void WorldBuilder::spawn(uint32_t entity, const std::string& from_entity, const std::string& count_field,
                         const std::string& parent_field, Location where) {
    SpawnOptions options;
    options.parent_field = parent_field;
    spawn(entity, from_entity, count_field, options, std::move(where));
}

void WorldBuilder::spawn(uint32_t entity, const std::string& from_entity, const std::string& count_field,
                         const SpawnOptions& options, Location where) {
    Game& g = *game_;
    if (entity >= g.entities.size()) return error(where, "spawn: unknown entity type");
    if (options.every == 0) return error(where, "spawn: every must be at least 1");
    if (options.offset >= options.every)
        return error(where, "spawn: offset " + std::to_string(options.offset) + " must be less than every (" +
                                std::to_string(options.every) + ")");
    SpawnDef s;
    s.from = from_entity;
    s.count_field = count_field;
    s.parent_field = options.parent_field;
    s.ordinal_field = options.ordinal_field;
    s.every = options.every;
    s.offset = options.offset;
    s.where = std::move(where);
    g.entities[entity].spawns.push_back(std::move(s));  // checked in finish(): it may name later entities
}

void WorldBuilder::define(const std::string& name, FieldType type, Location where) {
    Game& g = *game_;
    if (!valid_identifier(name)) error(where, "invalid define name '" + name + "'");
    for (const auto& d : g.defines)
        if (d.name == name) error(where, "define '" + name + "' declared twice");
    if (is_small(type)) error(where, "defines can't be small fields: use " + std::string(type_name(base_type(type))));
    if (type == FieldType::Ref || type == FieldType::Money64) error(where, "defines can't be refs or money64");
    g.defines.push_back({name, type, std::move(where)});
    g.define_values.push_back(0);
    define_given_.push_back(false);
}

void WorldBuilder::set_define(const std::string& name, int64_t raw, Location where) {
    Game& g = *game_;
    for (size_t i = 0; i < g.defines.size(); ++i)
        if (g.defines[i].name == name) {
            if (i < define_given_.size()) define_given_[i] = true;  // even if refused below: that error says enough
            // stored as one 32-bit word: count is unsigned, the other types signed
            const bool count = g.defines[i].type == FieldType::Count;
            if (count ? raw < 0 || raw > int64_t(UINT32_MAX) : raw < INT32_MIN || raw > INT32_MAX)
                return error(where, "define '" + name + "': raw value " + std::to_string(raw) + " does not fit its type");
            g.define_values[i] = static_cast<int32_t>(static_cast<uint32_t>(raw));
            return;
        }
    error(where, "'" + name + "' is not declared in schema `defines`");
}

uint32_t WorldBuilder::modifier_key(const std::string& name, uint32_t entity, FieldType type,
                                    const std::string& inherit_field, Location where) {
    Game& g = *game_;
    if (!valid_identifier(name)) error(where, "invalid modifier key '" + name + "'");
    if (g.modifier_key_index(name) >= 0) error(where, "modifier key '" + name + "' declared twice");
    if (type != FieldType::Rate && type != FieldType::Quantity && type != FieldType::Int)
        error(where, "modifier key '" + name + "' must be rate, quantity or int");
    ModifierKeyDef k;
    k.name = name;
    k.entity = entity;
    k.type = type;
    k.inherit_field = inherit_field;
    k.where = std::move(where);
    g.modifier_keys.push_back(std::move(k));
    return static_cast<uint32_t>(g.modifier_keys.size() - 1);
}

uint32_t WorldBuilder::bundle(const std::string& name, const std::vector<std::pair<uint32_t, int32_t>>& values,
                              Location where) {
    Game& g = *game_;
    if (g.bundle_index(name) >= 0) error(where, "modifier '" + name + "' defined twice");
    g.bundles.push_back({name, values, std::move(where)});
    return static_cast<uint32_t>(g.bundles.size() - 1);
}

void WorldBuilder::modifier_capacity(uint32_t capacity) { game_->modifier_capacity = capacity; }

void WorldBuilder::stage(const std::string& name, const std::string& for_each, const std::string& glsl,
                         const std::vector<std::string>& clear, Location where) {
    Game& g = *game_;
    StageDef s;
    s.name = name;
    s.for_each = for_each;
    // CRLF -> LF: the same rules checked out with Windows line endings must give the same
    // checksum and SPIR-V cache keys as everywhere else
    s.source.reserve(glsl.size());
    for (size_t i = 0; i < glsl.size(); ++i)
        if (glsl[i] != '\r' || i + 1 == glsl.size() || glsl[i + 1] != '\n') s.source += glsl[i];
    s.where = where;
    if (!valid_identifier(name)) error(where, "invalid stage name '" + name + "'");
    if (!g.entity(for_each)) error(where, "stage '" + name + "': unknown for_each entity '" + for_each + "'");
    s.clear = known_fields(clear, where);
    g.stages.push_back(std::move(s));
}

// The fields of a `clear` list that exist; an error for each other one.
std::vector<std::string> WorldBuilder::known_fields(const std::vector<std::string>& clear, const Location& where) {
    std::vector<std::string> out;
    for (const auto& c : clear) {
        const size_t dot = c.find('.');
        const EntityDef* e = dot == std::string::npos ? nullptr : game_->entity(c.substr(0, dot));
        if (!e || !e->field(c.substr(dot + 1))) error(where, "clear: unknown field '" + c + "'");
        else out.push_back(c);
    }
    return out;
}

void WorldBuilder::clear(const std::vector<std::string>& fields, uint32_t every, uint32_t offset, Location where) {
    if (every == 0) return error(where, "clear: every must be at least 1");
    if (offset >= every)
        return error(where, "clear: offset " + std::to_string(offset) + " must be less than every (" +
                                std::to_string(every) + ")");
    if (fields.empty()) return error(where, "clear: no fields given");
    ClearDef c;
    c.fields = known_fields(fields, where);
    c.every = every;
    c.offset = offset;
    c.where = std::move(where);
    game_->clears.push_back(std::move(c));
}

void WorldBuilder::stage_dispatch(const std::string& stage, Dispatch dispatch, Location where) {
    for (auto& s : game_->stages)
        if (s.name == stage) {
            s.dispatch = dispatch;
            return;
        }
    error(where, "dispatch: unknown stage '" + stage + "'");
}

void WorldBuilder::stage_schedule(const std::string& stage, uint32_t every, uint32_t offset, Location where) {
    if (every == 0) return error(where, "stage '" + stage + "': every must be at least 1");
    if (offset >= every)
        return error(where, "stage '" + stage + "': offset " + std::to_string(offset) + " must be less than every (" +
                                std::to_string(every) + ")");
    for (auto& s : game_->stages)
        if (s.name == stage) {
            s.every = every;
            s.offset = offset;
            return;
        }
    error(where, "schedule: unknown stage '" + stage + "'");
}

uint32_t WorldBuilder::create(uint32_t entity, const std::string& id, Location where) {
    Game& g = *game_;
    EntityTable& t = g.tables.at(entity);
    const EntityDef& e = g.entities[entity];
    if (t.count >= e.capacity) {
        error(where, "more '" + e.name + "' entities than capacity " + std::to_string(e.capacity));
        return SKIPPED_ROW;
    }
    const uint32_t row = t.count++;
    if (!id.empty() && !t.ids.emplace(id, row).second) error(where, "duplicate id '" + id + "'");
    return row;
}

void WorldBuilder::set(uint32_t entity, uint32_t row, const std::string& field, int64_t raw, uint32_t index,
                       Location where) {
    Game& g = *game_;
    if (row == SKIPPED_ROW) return;
    const EntityDef& e = g.entities.at(entity);
    const int f = e.field_index(field);
    if (f < 0) {
        error(where, "'" + e.name + "' has no field '" + field + "'");
        return;
    }
    const FieldDef& fd = e.fields[size_t(f)];
    if (index >= fd.size || row >= e.capacity) {
        error(where, "index out of range for field '" + field + "'");
        return;
    }
    if (is_small(fd.type) && !fits(fd.type, raw))
        return error(where, "field '" + field + "': " + detail::misfit_text(fd.type, raw));
    auto& column = g.tables[entity].columns[size_t(f)];
    if (column.empty()) return;  // field() refused its size and said so
    set_raw(column, fd, size_t(row) * fd.size + index, raw);
}

uint32_t WorldBuilder::create_rows(uint32_t entity, uint32_t count, Location where) {
    Game& g = *game_;
    EntityTable& t = g.tables.at(entity);
    const EntityDef& e = g.entities[entity];
    if (count > e.capacity - t.count) {
        error(where, "more '" + e.name + "' entities than capacity " + std::to_string(e.capacity));
        return SKIPPED_ROW;
    }
    const uint32_t first = t.count;
    t.count += count;
    return first;
}

void WorldBuilder::set_rows(uint32_t entity, uint32_t first_row, const std::string& field,
                            std::span<const int32_t> words, Location where) {
    Game& g = *game_;
    if (first_row == SKIPPED_ROW) return;
    const EntityDef& e = g.entities.at(entity);
    const int f = e.field_index(field);
    if (f < 0) return error(where, "'" + e.name + "' has no field '" + field + "'");
    const FieldDef& fd = e.fields[size_t(f)];
    const size_t per_row = size_t(fd.size) * fd.words();
    if (words.size() % per_row != 0)
        return error(where, std::to_string(words.size()) + " words are not whole rows of field '" + field + "' (" +
                                std::to_string(per_row) + " words per row)");
    if (first_row > e.capacity || words.size() / per_row > e.capacity - first_row)
        return error(where, "rows out of range for field '" + field + "'");
    if (const size_t bad = detail::first_misfit(fd.type, words.data(), words.size()); bad < words.size())
        return error(where, "field '" + field + "', row " + std::to_string(first_row + bad / per_row) + ": " +
                                detail::misfit_text(fd.type, words[bad]));
    auto& column = g.tables[entity].columns[size_t(f)];
    if (column.empty()) return;  // field() refused its size and said so
    std::copy(words.begin(), words.end(), column.begin() + std::ptrdiff_t(size_t(first_row) * per_row));
}

void WorldBuilder::add_modifier(uint32_t bundle, uint32_t entity, uint32_t row, int32_t scale, uint32_t duration) {
    if (row == SKIPPED_ROW) return;
    game_->initial_modifiers.push_back({bundle, entity, row, scale, duration});
}

std::unique_ptr<Game> WorldBuilder::finish() {
    Game& g = *game_;
    for (size_t i = 0; i < g.defines.size() && i < define_given_.size(); ++i)  // defines added through game()
        if (!define_given_[i])                                                // directly are not tracked
            g.warnings.push_back({g.defines[i].where, "define '" + g.defines[i].name + "' has no value, so it is 0"});
    for (size_t e = 0; e < g.entities.size(); ++e) {
        g.tables[e].def = &g.entities[e];
        for (const auto& f : g.entities[e].fields)
            if (base_type(f.type) == FieldType::Ref) {
                const EntityDef* to = g.entity(f.ref_entity);
                if (!to)
                    error(f.where, "reference to unknown entity '" + f.ref_entity + "'");
                else if (to->capacity > most_rows(f.type))
                    error(f.where, "field '" + f.name + "': a " + type_name(f.type) + " can refer to at most " +
                                       std::to_string(most_rows(f.type)) + " rows, and '" + to->name + "' has room for " +
                                       std::to_string(to->capacity));
            }
        // rules get <entity>_<field>_set() for a small field: no other field may take that name
        for (const auto& f : g.entities[e].fields) {
            if (!is_small(f.type)) continue;
            const std::string setter = g.entities[e].name + "_" + f.name + "_set";
            for (const auto& other : g.entities)
                for (const auto& o : other.fields)
                    if (other.name + "_" + o.name == setter)
                        error(o.where, "field '" + o.name + "': rules already have " + setter + "() for the small field '" +
                                           f.name + "'");
        }
    }
    for (auto& e : g.entities) {
        if (!e.spawns.empty() && !e.dynamic)
            error(e.spawns[0].where, "spawn: '" + e.name + "' is not a dynamic entity type");
        if (e.dynamic && e.capacity >= DYNAMIC_ROWS_LIMIT)
            error(e.where, "dynamic entity '" + e.name + "': " + DYNAMIC_ROWS_TEXT);
        for (auto& s : e.spawns) {
            const std::string what = "spawn of '" + e.name + "': ";
            s.from_entity = g.entity_index(s.from);
            s.count_index = s.parent_index = s.ordinal_index = -1;
            if (s.from_entity < 0) {
                error(s.where, what + "unknown entity '" + s.from + "'");
                continue;
            }
            const EntityDef& from = g.entities[size_t(s.from_entity)];
            s.count_index = from.field_index(s.count_field);
            if (s.count_index < 0 || base_type(from.fields[size_t(s.count_index)].type) != FieldType::Count ||
                from.fields[size_t(s.count_index)].size != 1) {
                error(s.where, what + "'" + s.count_field + "' is not a single count field of '" + from.name + "'");
                s.count_index = -1;
            }
            if (!s.ordinal_field.empty()) {
                s.ordinal_index = e.field_index(s.ordinal_field);
                const FieldDef* o = s.ordinal_index >= 0 ? &e.fields[size_t(s.ordinal_index)] : nullptr;
                const FieldType holds = o ? base_type(o->type) : FieldType::Ref;
                if ((holds != FieldType::Int && holds != FieldType::Count) || o->size != 1 ||
                    s.ordinal_field == s.parent_field) {
                    error(s.where, what + "ordinal '" + s.ordinal_field + "' is not a single int or count field of '" +
                                       e.name + "' (other than its parent field)");
                    s.ordinal_index = -1;
                }
            }
            if (s.parent_field.empty()) continue;
            s.parent_index = e.field_index(s.parent_field);
            const FieldDef* p = s.parent_index >= 0 ? &e.fields[size_t(s.parent_index)] : nullptr;
            if (!p || base_type(p->type) != FieldType::Ref || p->ref_entity != from.name || p->size != 1) {
                error(s.where, what + "'" + s.parent_field + "' is not a single ref:" + from.name + " field of '" + e.name + "'");
                s.parent_index = -1;
            }
        }
    }
    for (auto& k : g.modifier_keys) {
        k.inherit_steps.clear();
        if (k.inherit_field.empty() || k.entity >= g.entities.size()) continue;
        // "district.region.realm": each name is a ref field of the entity the one before leads to
        std::vector<uint32_t> chain{k.entity};
        bool ok = true;
        for (size_t at = 0; ok && at <= k.inherit_field.size();) {
            const size_t dot = std::min(k.inherit_field.find('.', at), k.inherit_field.size());
            const std::string name = k.inherit_field.substr(at, dot - at);
            at = dot + 1;
            const EntityDef& from = g.entities[chain.back()];
            const std::string what = "modifier key '" + k.name + "': inherit field '" + name + "' ";
            const int fi = from.field_index(name);
            const FieldDef* f = fi >= 0 ? &from.fields[size_t(fi)] : nullptr;
            const bool is_ref = f && base_type(f->type) == FieldType::Ref;
            const int to = is_ref ? g.entity_index(f->ref_entity) : -1;
            ok = false;
            if (!is_ref)
                error(k.where, what + "is not a ref field of '" + from.name + "'");
            else if (f->size != 1)  // the generated accessor reads one parent per row
                error(k.where, what + "must hold one ref, not " + std::to_string(f->size));
            else if (f->ref_entity == from.name)  // the totals are one column per entity type
                error(k.where, what + "must refer to another entity type");
            else if (to >= 0 && std::find(chain.begin(), chain.end(), uint32_t(to)) != chain.end())
                error(k.where, what + "leads back to '" + f->ref_entity + "', which the key already passes through");
            else if (to >= 0) {  // an unknown entity is reported with the field
                k.inherit_steps.push_back({uint32_t(fi), uint32_t(to)});
                chain.push_back(uint32_t(to));
                ok = true;
            }
        }
        if (!ok) k.inherit_steps.clear();
    }
    check_generated_names(g);  // needs the spawn lines and inherit chains resolved above
    if (g.modifier_capacity == 0) error({}, "modifier capacity must be positive");
    detail::lint_stage_order(g);  // warnings: stages whose result can depend on thread order
    return std::move(game_);
}

}  // namespace terni
