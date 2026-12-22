# Changelog

Terni follows semantic versioning from 1.0. Before 1.0, any minor version may change
the API; changes are listed here.

## 0.2.0 (2026-12-22)

Better random numbers, a fixed desync, and saves and mods from other people handled safely.
Results differ from 0.1.0, so all peers of a match must run 0.2.

### Breaking

- **`rng_roll()` (GLSL) and `terni::rng::roll()` (C++) return other values**, so the results
  of every game that uses them change. The old hash summed its inputs, so in worlds with
  about a million rows whole patterns of rolls came back, shifted by some rows and ticks;
  now entity, tick and salt are mixed one after another. What to do:
  - Refuse a match between peers with different minor versions of Terni. `game_checksum()`
    does not cover this change, so compare Terni's version as well.
  - Play replays recorded with 0.1 with 0.1. Saves from 0.1 still load, but continue with
    other rolls than 0.1 would have given.
  - Update the state hashes your tests pin, and ship a new SPIR-V cache if you ship one.
- **`WorldBuilder::set()` and the default in `WorldBuilder::field()` report a value that does
  not fit a 32-bit field** as an error; before, they silently kept its low 32 bits
  (5,000,000,000 in an `int` became 705,032,704). What to do if a world now reports "does
  not fit": pass the number the field should hold, `0xFFFFFFFF` instead of -1 in a `count`,
  and `int32_t(x)` for a `uint32_t` that holds the bits of a negative `int`. `NO_ROW` and -1
  both still mean no row in a ref, and money64 is not affected. In data folders, a ref
  default below -1 is now an error too.
- The benchmark is now `terni_bench 3`; its results do not compare with earlier versions.

### Fixed

- In games with dynamic entity types, modifiers changed between `begin_tick()` and
  `end_tick()` could give another state than the same calls made after the tick, and so
  desync lockstep peers that collect their ticks at different moments. When a row died in
  that tick, its modifiers were removed after the host's changes instead of before them.
  `add_modifier()`, `set_modifier_scale()`, `remove_modifier()` and the C calls over them
  now collect the tick first in such games, so they can block. Results change only for
  hosts that made these calls while a tick ran; they now match those of `tick()`. All
  peers of a match need this fix. To avoid the wait, make these calls once `tick_ready()`
  says the tick is done. Games without dynamic entity types are not affected.
- A crafted save with a valid content hash could make `GameSim::load()` and
  `save_snapshot()` use gigabytes of memory, or make a load by name read out of bounds.
  Counts are checked against the size of the file, and saves with unknown field types, a
  broken modifier free list or expiries, or alive rows past the capacity are refused.
  Valid saves load as before.
- A very large `capacity` or `size` in a data folder made `load_game()` throw and
  `terni_check` abort. A field that would take more than 4 GiB on the GPU is now an error
  with file and line that names the limit. `terni_check` ends with NOT READY if loading
  fails in any other way.
- A game file that could be read only in part (too little memory, a failing disk)
  loaded as if it ended there. It is now an error.
- Names that load but cannot compile are errors at their line in the schema, instead
  of shader compile errors in generated code or a crash in the compiler: names that become
  the same one in rules (`a.b_c` and `a_b.c`, entity types `town` and `Town`), and defines
  named like a word that GLSL reserves (`float`, `filter`, `input`). Games that compiled
  before still load.
- A `GameSim` that fails to start (a buffer too large for the device, not enough
  memory, a lost device) leaves no Vulkan objects behind, so a host can go on to try
  another device. Buffer sizes are checked before anything is allocated.
- `Game::set_capacity()` and `terni_set_capacity()` refuse 16,777,216 rows or more
  for a dynamic entity type, as building the world already did.
- `tick_checked()` could crash when called again after it ran out of memory.

### Changed

- Vulkan drivers layered on another API, such as MoltenVK on Metal, are listed as devices
  (`VK_KHR_portability_enumeration`), and their devices get `VK_KHR_portability_subset`
  as the specification requires. Nothing changes on Linux or Windows.
- A device with too few storage buffers per shader stage names both numbers in its error:
  how many it has and how many the game needs.
- The CMake function `terni_add_shaders`, never documented, is now `terni_test_shaders` and
  exists only when Terni's tests are built. A host that compiles compute shaders of its own
  against Terni's GLSL library uses the installed `share/terni/shaders` with its own tools.

## 0.1.0 (2026-12-08)

The first public version. Terni runs the tick of a grand-strategy game as Vulkan compute
shaders, with bit-identical results on every GPU and CPU, so that it can drive lockstep
multiplayer.

### Core and determinism

- 32-bit fixed point (Q24.8 quantities, Q16.16 rates) with identical results on CPU and
  GPU; exact 64- and 128-bit integers in GLSL; stateless randomness (`rng_roll`); sums
  through integer atomics.
- Load-time warnings for stages whose result can depend on the order their threads run
  in (a deliberate line is marked `// terni: order ok`), and `GameSim::tick_checked()` to
  confirm at run time.
- Rules that go wrong behave the same everywhere: where the device has
  robustBufferAccess2 (every current desktop driver, at no measurable cost), a rule that
  reads or writes past a field's end reads 0 and writes nothing (`DeviceInfo::robustness`),
  and a lost device, for example after a rule ran too long, throws `terni::DeviceLost`.

### Describing a world

- `WorldBuilder` in code, or `load_game()` from a folder in Paradox script syntax (schema,
  common, history, rules), with errors and warnings as `file:line` diagnostics. The parser
  reads the script files of Paradox titles without errors.
- Field types: `quantity`, `rate`, `agg`, `int`, `count`, `ref`, `money64`, and small fields
  of 1 and 2 bytes (`int8`, `int16`, `count8`, `count16`, `ref8:x`, `ref16:x`) chosen field
  by field. A sized field holds several values per row.
- Defines: named constants that rules read as `D.name` and host code (tooltips, AI, UI)
  as `Game::define(name)`. A value that does not fit its type is rejected, and a define
  never given a value gets a warning.
- `Game::set_capacity(entity, rows)` sizes an entity type before the world starts, for
  example for the map a match picks. One compiled set of rules serves every capacity
  (`<ENTITY>_CAPACITY` is a specialization constant, not a `#define`).
- `WorldBuilder::create_rows()` and `set_rows()` set a starting state in bulk.

### Rules

- Each stage is a GLSL compute shader with one thread per row, or one workgroup per row
  (`dispatch = workgroup`), run in the order `rules/stages.txt` lists them.
- Stage schedules (`every = 30 offset = 29`, `WorldBuilder::stage_schedule`) run a stage
  only in some ticks. `clear` lists zero fields at the start of a tick, with a stage or on
  a schedule of their own (`new_month = { clear = { realm.spent } every = 30 }`,
  `WorldBuilder::clear()`).
- Small fields are read and written with functions (`pop_job(i)`, `pop_job_set(i, v)`)
  that compute in 32 bits. A value that does not fit becomes the nearest one that does,
  the same on every device, and `tick_checked()` names it (`OrderIssue::misfit`). A device
  without 8 and 16-bit storage (`DeviceInfo::small_fields`) stores them in 32 bits with
  the same results (`GameSim::widened()`; `GameSimOptions::widen_small_fields` does so
  anywhere, for tests).
- `DIV_DEFINE(a, name)` gives exactly `a / D.name` without dividing. With one division per
  row GPUs gain little or nothing from it, so new rules should divide plainly; only rules
  with several divisions per row, and software devices, gain much.

### Entities that come and go

- An entity type marked `dynamic = yes` (`WorldBuilder::entity_dynamic`) has rows that are
  created and destroyed during play. Rules get `<entity>_alive(i)`, `<entity>_destroy(i)`
  and `<entity>_generation[i]`, and loops skip rows that are not alive.
- Rules ask for new rows through a count field (`spawn = { from = province count = raise
  parent = home }`, `WorldBuilder::spawn`), on a schedule if wanted (`every`, `offset`,
  `SpawnOptions`), and `ordinal = field` numbers the rows each asker gets. New rows are
  given out on the device, the same way everywhere: the lowest free row first, and a
  destroyed row rests for one tick.
- The host gets `GameSim::create_entity`, `destroy_entity`, `entity_alive`,
  `entity_generation`, `entity_count`, `entities_alive`, `alive_bits` (one bit per row, in
  one call) and `entities_free` (so a command can be refused before it is applied).
- A game without dynamic entity types gets none of their built-in stages.

### Modifiers

- Additive keys, bundles and timed instances, inherited through a ref field or a chain of
  them (`inherit = { district region realm }`, `"district.region.realm"` in code). Totals
  are exact, and breakdowns for tooltips are answered without waiting for the GPU.

### Running a world

- `GameSim` runs every stage in one pre-recorded command buffer per tick, on any Vulkan
  1.3 device.
- Host writes are batched and apply in the order they were made;
  `write_field(entity, field, row, index, words)` changes some values of one row of a sized
  field. Per-tick readbacks (`read_each_tick()`, `tick_result()`) copy only the rows in use;
  `tick_result_bytes()` gives small fields packed.
- `begin_tick()`, `tick_ready()` and `end_tick()` run a tick without blocking, so the host
  keeps rendering; commands made meanwhile apply to the next tick. `GameSimOptions::spin_us`
  makes waits for a small tick spin before they sleep.
- Choosing the device: the GPU a Vulkan or DirectX renderer uses
  (`GameSimOptions::device_luid`, `DeviceInfo::luid`), a software Vulkan driver such as
  lavapipe shipped with the game for machines without a usable GPU (`add_vulkan_driver()`,
  `DeviceInfo::cpu()`), and `GameSim::move_to_device()` to continue on another device with
  the same state. `list_devices()` is empty where there is no Vulkan driver.
- Measurements: `GameSim::stage_times()` gives each stage's GPU time, and
  `device_health()` compares recent ticks, timed on the device's own clock, with the usual
  and says when the device has become slow.
- A running `GameSim` keeps no host copy of the fields; reads, saves and loads move 8 MiB
  at a time.
- `ComputeRunner` and `VulkanContext`, the layer under `GameSim`, are public too.

### Saves and multiplayer

- Complete, versioned saves that continue bit-identically on any device; `game_checksum()`
  over everything that defines behaviour, and `terni/version.hpp`
  (`TERNI_VERSION_STRING`, `terni::version_major`, ...), which lockstep peers compare
  along with it.
- `load(bytes, SaveMatch::ByName)` loads a save from another version of the game by name:
  added fields and entity types start as the game describes them, removed ones are
  dropped, sizes, capacities and widths may change if every value fits, and what cannot
  be fitted is refused. It returns what it changed. `save_checksum()` tells which game a
  save is from.

### Finding a desync

- `GameSim::field_hashes()` hashes every field on the device and reads back two words per
  field (0.3 ms instead of about 30 ms for a snapshot of a million pops on a laptop RTX
  4050); `field_hashes(snapshot)` gives the same values on the host, and
  `entity_hashes()` one per entity type.
- `differences(a, b)` names the fields and rows where two snapshots differ, and
  `save_snapshot(bytes)` reads a save on the host; `terni_diff a.sav b.sav` does the same
  for two save files.

### Mods and shipping

- `load_game({game, mod, ...})` loads mod folders on top of the game's, a file with the same
  path replacing the game's; messages name the folder a file came from
  (`StageDef::source_file`).
- `terni_check <game folder> [mod folder ...]` is what a modder runs before publishing: the
  files a mod replaces and adds and those never read, every error and warning, compile
  errors, order problems at run time, the same state on every device, and a `ready` or
  `NOT READY` verdict.
- A SPIR-V cache keyed by source, not by compiler, which several worlds and programs may
  fill at once; `compile_rules()`. `Terni::runtime` is a build without the shader compiler
  that runs rules from the cache (`cache_only`), and `terni_compile_rules` is the rule
  compiler a game that links it ships beside itself, so mods can change rules.
- Licence notices to ship beside a game: `notices/Terni-NOTICES.txt` (with the rule
  compiler's libraries) and `notices/Terni-runtime-NOTICES.txt`, installed by
  `cmake --install` (`TERNI_NOTICES_DIR`).

### Platforms, C API and C#

- Linux, and Windows with Visual Studio 2022 and 2026 (MSVC) or MinGW-w64, with the same
  checksums, SPIR-V cache keys and results on all of them. Paths are UTF-8 on every
  platform, and rule files read the same whatever their line endings. `CMakePresets.json`
  for each platform; OpenMP is optional.
- `include/terni/terni.h`: plain C functions over a world handle, in the shared libraries
  `terni` (with the rule compiler) and `terni_runtime`, which export nothing else. It covers
  what hosts of data-folder games use, and adds a starting state written by the host, one
  bundle added to many rows in one call, a modifier replaced in one call, the device a
  renderer uses (`terni_find_device()`) and a software driver shipped with the game
  (`terni_add_shipped_driver()`). `terni_start_options_init()` passes the size of the
  caller's struct, so a newer library never writes past an older program's.
- `bindings/csharp/Terni`: a wrapper over the C API for .NET Standard 2.1 (.NET, Mono,
  Unity) that depends on no engine; failures are exceptions.
- [Releases and compatibility](docs/releases.md) says what counts as a breaking change and
  which platforms are supported. Each release has packages for Linux (built on Debian 12),
  Visual Studio and MinGW, built and tested by a workflow; `cmake --install` installs the
  tools too.

### Tools

- `terni_run` runs a data folder on every device and compares state hashes;
  `terni_script_check` reads a corpus of Paradox script files; `terni_check`,
  `terni_diff` and `terni_compile_rules` are above.
- `terni_bench` runs a grand-strategy world (up to 100 million pops, markets, modifiers,
  armies that come and go) on every Vulkan device and on a multithreaded C++
  implementation of the same rules, and every run must end in the same state. It reports
  the time per tick with and without reading every pop back, per stage too, its spread up
  to p99, and with `--frame-load` the same beside a stand-in for a renderer on the same
  GPU; it writes JSON results ([Benchmark](docs/benchmark.md)).

### Licence

- LGPL 2.1 with the Terni Linking Exception 1.1: static linking is allowed, games have no
  relinking or reverse-engineering terms to meet, compiled shaders belong to the game, and
  Terni may be shipped with libraries under the Apache License 2.0, such as shaderc.
