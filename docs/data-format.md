# Data format

A game folder holds four subfolders. `load_game(root)` reads every `.txt` file in
each one, in file-name order, in the Paradox script syntax (`key = value`,
`key = { ... }`, `#` comments). Problems never throw: they are collected in
`game->errors` and `game->warnings` as `file:line: message`.

```
my_game/
  schema/      what exists: entity types, fields, constants, modifier keys
  common/      values: constants, and modifier bundles in common/modifiers/
  history/     the starting state: one block per entity
  rules/       stages.txt (the tick order) and one <stage>.glsl per stage
```

Everything a mod may change is in these folders. A mod is a folder laid out the same
way, holding only the files it changes or adds ([Mods](#mods)).

## Names

Entity, field, define, modifier key, bundle and stage names become GLSL identifiers:
ASCII letters, digits and `_`, not starting with a digit, `gl_` or `terni`.

Rules see a field as `<entity>_<field>` (all the names are listed in
[Writing rules](writing-rules.md#what-a-rule-can-use)), so two names that differ in the
schema can become the same one in a rule. That is an error at the later of the two:

- `a.b_c` and `a_b.c` are both `a_b_c`.
- Entity types `town` and `Town` both get `TOWN_CAPACITY`: do not tell entity types, or
  fields with a `size`, apart by upper and lower case alone.
- `town.pop_buf` clashes with `town.pop`, whose buffer is called `town_pop_buf`.

A define stands alone in the generated code, so it cannot be a word that GLSL reserves,
such as `float`, `filter`, `input`, `active` or `common`. Entity, field and modifier key
names can be, as they are only ever part of a longer name: `float.input` is
`float_input`. An entity type cannot be named `gl`.

## schema/

### Entity types

```
planet = {
    capacity      = 4096                          # most rows this type can hold (Game::set_capacity changes it)
    owner         = ref:empire                    # field = type
    pop           = quantity
    stability     = { type = rate default = 50 }  # a starting value for every row
    stock         = { type = agg size = 3 }       # three values per row
    unrest_events = count
}
```

| Field type | Value | Notes |
| --- | --- | --- |
| `quantity` | Q24.8 | about ±8.4 million with 1/256 steps |
| `rate` | Q16.16 | about ±32,768 with 1/65,536 steps |
| `agg` | 32-bit integer | whole units; sums over many entities |
| `int` | 32-bit integer | |
| `count` | 32-bit unsigned | |
| `ref:<entity>` | row index | written as the target's `id` in history |
| `money64` | 64-bit integer | two words on the GPU |
| `int8`, `int16` | -128 to 127, -32,768 to 32,767 | [small fields](concepts.md#small-fields): 1 or 2 bytes a value |
| `count8`, `count16` | 0 to 255, 0 to 65,535 | small |
| `ref8:<entity>`, `ref16:<entity>` | row index | small; the entity type may have at most 255 or 65,535 rows |

A value or default that does not fit a small field is an error.

`size = N` gives each row N values. `default` is written in the field's own units
(`default = 50` on a rate means 50.0).

One field may take at most 4 GiB on the GPU: `capacity` times `size` may be up to about 1,073
million 32-bit values, half as many `money64`, twice or four times as many small ones. A
larger one is an error. A device may allow less, which is an error when the game starts on it.

### Dynamic entity types

```
army = {
    capacity = 4096
    dynamic  = yes                                               # rows are created and destroyed during play
    spawn    = { from = province  count = raise  parent = home } # provinces ask for armies (optional, repeatable)
    home     = ref:province
    strength = { type = int  default = 100 }
}
```

- `dynamic = yes` gives rules `army_alive(i)`, `army_destroy(i)` and
  `army_generation[i]`, and makes loops skip rows that are not alive. The fields may
  not be named `alive`, `alive_bits`, `destroy` or `generation`, and the capacity must
  be under 16,777,216.
- `spawn` lets rules ask for new rows. `from` is the entity type that asks, `count` one
  of its `count` fields (how many rows a row wants; a small one will do), and `parent`, if
  given, a `ref:<from>` field (or a small one) of the new rows that is set to the row that asked. Several
  `spawn` blocks are served in the order written.
- `ordinal`, if given, names an `int` or `count` field (small or not) of the new rows: the rows one
  asking row gets in a tick are numbered 0, 1, 2, ... in the order they are created.
- `every` and `offset` give the line a schedule, as for a stage: with
  `every = 30  offset = 29` rows are given out only at the end of every 30th tick, and
  asking rows keep their count until then.

```
pop = {
    capacity = 200000
    dynamic  = yes
    spawn    = { from = province  count = new_pops  parent = home  ordinal = nth  every = 30  offset = 29 }
    ...
}
```
- History creates the starting rows as for any entity type; a new row gets each
  field's `default`.

See [Writing rules](writing-rules.md#entities-that-come-and-go) for how rules use them.

### Constants

```
defines = {
    growth_rate = rate
    max_armies  = int
}
```

Give every declared define a value in `common/`; one without a value is 0, with a
warning at its line in the schema.

### Modifier keys

```
modifier_keys = {
    pop_growth     = { applies_to = planet  type = rate  inherit = owner }
    tax_efficiency = { applies_to = planet  type = rate }
    research       = { applies_to = empire  type = rate }
    unrest         = { applies_to = province  type = rate  inherit = { district region realm } }
}
modifiers = { capacity = 65536 }   # most modifier instances alive at once (optional)
```

`type` is `rate`, `quantity` or `int`. `inherit` names a single-valued `ref` field of
the key's entity that points to another entity type; the entity's total is then its
own plus that row's.

A list inherits in several steps, nearest first. With `inherit = { district region
realm }`, the first name is a field of the province, the second a field of the district
and the third a field of the region. A province's total is its own, plus its
district's, plus that district's region's, plus that region's realm's. Each entity type
can appear once in the list. A ref that points at no row ends the chain there.

A bundle value for a key that does not apply to an entity is
ignored on that entity, as in Paradox games.

## common/

Values of the constants, one per line:

```
growth_rate = 0.02     # 2 % per tick
max_armies  = 512
```

Decimal text is converted to fixed point with integer math only (truncating toward
zero), so every machine reads the same bits. `yes`/`no` are 1/0 for integer types.

### common/modifiers/

Bundles: named sets of key values.

```
good_harvest = { pop_growth = 0.01 }
war_economy  = { pop_growth = -0.005  tax_efficiency = 0.25 }
```

## history/

The starting state: one block per entity, in file order. `id` names the row so that
other entities can refer to it; refs are resolved across all history files.

```
empire = { id = ROM  treasury = 1000  stock = { 100 50 20 } }
planet = { id = latium  owner = ROM  housing = 12000  pop = 8200.5
           add_modifier = { name = good_harvest  duration = 24  scale = 1.5 } }
```

- A sized field takes `{ v1 v2 ... }` with exactly `size` values.
- `add_modifier` applies a bundle at the start: `name`, optional `duration` (ticks)
  and `scale` (default 1).
- Rows in use (the count) are the rows created here. Games that generate their world
  in code set rows with `WorldBuilder` or by filling `Game::tables` before starting
  (from the C API: `terni_set_start_count()` and `terni_write_start()`).

## rules/

### stages.txt

The tick order, one line per stage:

```
planet_growth   = { for_each = planet }
empire_income   = { for_each = planet  clear = { empire.income } }
empire_treasury = { for_each = empire }
province_sums   = { for_each = province  dispatch = workgroup }
monthly_taxes   = { for_each = province  every = 30  offset = 29  clear = { realm.tax } }
```

| Key | Meaning |
| --- | --- |
| `for_each` | The entity type whose rows the stage visits; sets the number of GPU threads |
| `clear` | Fields set to zero at the start of every tick in which the stage runs, before the first stage (accumulators) |
| `dispatch` | `thread` (default, one thread per row) or `workgroup` (256 threads per row) |
| `every` | Run the stage only every N ticks (default 1, every tick) |
| `offset` | With `every`: which of those ticks, 0 to N-1 (default 0) |

A stage with `every = 30 offset = 29` runs in the ticks where `terni.tick` (the ticks
completed before it) is 29, 59, 89, and so on: the last day of each 30-day month. In the
other ticks it is not dispatched at all, so it costs nothing. Its `clear` fields are
zeroed only in the ticks it runs, so a monthly total stays readable, by the host and by
other stages, until the next month replaces it.

A line with only `clear` (and a schedule) is not a stage and needs no rule source. Its
fields are zeroed at the start of the ticks it names, before the first stage, wherever the
line stands in the file:

```
new_month = { clear = { realm.spent  province.raised }  every = 30 }
```

It costs no dispatch. Use it when the rules that add to a field run every day and the
total should start again each month.

### &lt;stage&gt;.glsl

The body of the stage: GLSL 4.60 with a `void main()`, using the names Terni
generates. See [Writing rules](writing-rules.md).

```glsl
void main() {
    FOR_EACH_PLANET(p) {
        planet_pop[p] += fx_mul(planet_pop[p], D.growth_rate + planet_mod_pop_growth(p));
    }
}
```

## Mods

A mod is a folder laid out like the game's, holding only what it changes. Load the game's
folder with the mods on top, in order:

```cpp
auto game = terni::load_game({"data/galaxy", "mods/faster_growth", "mods/more_planets"});
```

In each subfolder, a file with the same name in a later folder replaces the earlier one,
and a file with a new name adds to the game. `rules/stages.txt` decides the tick order,
so a mod that adds a stage ships its own `stages.txt`; a stage's source is the last
`rules/<stage>.glsl` found. A mod that replaces `common/defines.txt` or a file in
`history/` replaces all of it, so it copies the values it does not change. Messages name
the folder a file came from (`faster_growth/rules/planet_growth.glsl:7: ...`).

Before publishing, a modder runs `terni_check <game folder> <mod folder>`. It lists the
files the mod replaces and adds and those the game never reads, loads the game with the
mod and reports every error and warning, compiles the rules, runs them on every device
(checking the first ticks for order problems and that every device ends in the same
state), and ends with `ready` or `NOT READY` and the game checksum with the mod.

## What the checksum covers

`game_checksum()` covers the schema (with capacities, including those changed with
`Game::set_capacity`), the define values, modifier keys and bundles, the modifier
capacity, the stages with their sources, `clear` lists, dispatch mode and schedule
(`every`, `offset`), and the `clear` lines that are no stage. It does not cover `history/`. Two peers with different rule files
are refused, and so is a save made with different rules, unless the game loads it by
name (`SaveMatch::ByName`, see [Embedding](embedding.md#saves-from-an-earlier-version-of-your-game)).

Line endings do not count: a rule file with Windows line endings (CRLF) is read as if it
had Unix ones (LF), so a game folder checked out on Windows has the same checksum as on
Linux.
