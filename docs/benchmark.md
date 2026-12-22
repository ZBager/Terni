# Benchmark

`terni_bench` measures how fast Terni runs a grand-strategy tick on your hardware, and
compares it with a CPU implementation of the same simulation. Anyone can run it, and
results from different machines can be compared.

Every result is checked. Each run must end with the same state hash as the others:
Terni on every Vulkan device, and the CPU reference at every thread count. A run whose
state differs is reported as invalid, not given a time.

## Run it

`terni_bench` is built by default when Terni is the top-level project
(`-DTERNI_BUILD_BENCHMARK=ON`). Build in Release, which is also the default:

```sh
cmake -S . -B build -G Ninja && cmake --build build
./build/terni_bench                    # the medium world (the baseline), every device, 1 to all CPU threads
./build/terni_bench --size large --json results.json
./build/terni_bench --list             # the sizes and the Vulkan devices
```

Close games, browsers with video, and anything else that uses the GPU first: a busy GPU
can make ticks many times slower. On a laptop, plug it in and use its performance
power mode.

| Option | Meaning |
| --- | --- |
| `--size NAME` | `tiny`, `small`, `medium` (default), `large`, `huge`, `giant` or `colossal` |
| `--provinces N`, `--pops-per-province N`, `--empires N`, `--markets N` | Change the size (the world is then called `custom`) |
| `--seed N` | Another starting state (default 1) |
| `--ticks N`, `--warmup N` | Ticks measured, after ticks not measured: 100 and 20, fewer for `huge` and larger (see the sizes below) |
| `--device I` | Only this Vulkan device (repeatable); `--no-gpu` for none |
| `--driver LIBRARY` | Add a Vulkan driver library, such as lavapipe |
| `--lavapipe-threads N` | Threads of Mesa's lavapipe (sets `LP_NUM_THREADS`) |
| `--threads LIST` | CPU reference thread counts: `1,2,8`; `powers` (default: 1, 2, 4, ... and all); `sweep` (every count from 1 to all); `all` |
| `--no-cpu` | No CPU reference |
| `--readback WHAT` | What comes back to system memory every tick: `pops` (default; every field of every pop, as a host that keeps a copy of the whole world would, and what `ui` reads) or `ui` (only province unrest and empire treasuries, as a game's map and interface would read) |
| `--frame-load PERCENT` | Also run every device beside a stand-in for a game's renderer, whose frames keep the GPU busy for PERCENT (1 to 95) of each 16.7 ms; see [Beside a renderer](#beside-a-renderer) |
| `--stages` | Also print the GPU time of every stage |
| `--json FILE` | Also write the results, the machine and the versions as JSON |

The exit code is 0 when every run finished with the same state, and 1 otherwise. A
device that cannot start the world, because it is too large for it, is shown as
skipped and does not change the exit code.

## The world

A small grand-strategy economy, built in code from a size and a seed
(`bench/bench_world.cpp`):

| Entity | Count (medium) | What it does |
| --- | --- | --- |
| Pop | 1,000,000 (100 per province) | Works a job making one of 8 goods, earns, pays tax, buys what it needs, grows or shrinks, changes job when unhappy |
| Province | 10,000 | Sums its pops, pays its empire, gains unrest, sometimes raises an army |
| Market | 500 | Sets a price for each good from supply and demand |
| Empire | 100 | Keeps a treasury, pays for armies and administration, changes its tax once a month |
| Army | up to 2,500, created and destroyed as provinces revolt | Wears down, is paid for, calms its province |

The sizes (`medium` is the baseline: the size results are quoted and compared at):

| Size | Provinces | Pops | Empires | Markets | Fields | Ticks (warm-up + measured) |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| `tiny` | 64 | 1,024 | 4 | 8 | 0.03 MiB | 20 + 100 |
| `small` | 1,000 | 50,000 | 20 | 50 | 1.3 MiB | 20 + 100 |
| `medium` | 10,000 | 1,000,000 | 100 | 500 | 26 MiB | 20 + 100 |
| `large` | 30,000 | 6,000,000 | 300 | 1,500 | 156 MiB | 20 + 100 |
| `huge` | 50,000 | 10,000,000 | 500 | 2,500 | 260 MiB | 10 + 50 |
| `giant` | 100,000 | 50,000,000 | 1,000 | 5,000 | 1.4 GiB | 5 + 30 |
| `colossal` | 100,000 | 100,000,000 | 1,000 | 5,000 | 2.7 GiB | 5 + 30 |

`huge`, `giant` and `colossal` are there to find the limits of a machine:

- Their fields must fit in the GPU's memory.
- One field of their pops must fit in a single storage buffer. lavapipe allows 128 MiB,
  so it runs `huge` but skips `giant` and `colossal`.
- The CPU reference takes seconds per tick on one thread, which is why these sizes
  measure fewer ticks.
- `colossal` needs about 7 GiB of RAM, and a run of every device and thread count takes
  a few minutes.

Each tick runs eight stages, using what real games use:

- stages with one thread per row, over pops, armies, markets and empires;
- a workgroup stage, in which 256 threads sum each province's pops;
- sums into other rows through integer atomics;
- modifiers with timed instances, inherited from empire to province;
- `rng_roll`;
- 64-bit treasuries;
- a monthly stage;
- dynamic entities, with Terni's built-in stages handing out new rows;
- [small fields](concepts.md#small-fields) where the values fit: a pop's job (`count8`),
  refs to empires and markets (`ref16`), an army's strength (`int8`). A pop's and an army's
  province is a `ref16` up to `huge`; `giant` and `colossal` have more provinces than a
  `ref16` reaches, so there it is a 32-bit `ref`.

Before every tick, the host adds a few modifiers for events (harvests, famines,
reforms). With every tick, every pop comes back to system memory, as a host that keeps
a copy of the whole world would want; `--readback ui` brings back only two fields, as a
game's map and interface would read.

The world has a version, printed as `terni_bench 3`. When the world, its rules or the
host's events change, the version goes up. Compare results only between runs with the
same version and size.

## The CPU reference

`bench/cpu_reference.cpp` runs the same eight stages in plain C++. It is written the way
a careful CPU engine would be:

- flat arrays in the same layout as Terni's, with no allocation per entity, and the
  small fields in 8 and 16-bit arrays;
- the same fixed-point and random functions (`terni::fx`, `terni::rng`);
- a pool of threads created once, with each stage's rows split statically between them;
- the large sums (pops' goods to markets, provinces' taxes to empires) kept per thread
  and combined after the stage, where Terni uses atomics; the small ones (armies,
  administration costs) through atomics, as in Terni.

After every tick its state is bit-identical to Terni's.

It is a fair baseline, not the fastest CPU code possible:

- It runs the same stages in the same order and does not fuse loops.
- It has no hand-written SIMD.
- It is compiled for the baseline instruction set (no `-march=native`), as a game
  shipped to players would be.

Loops with too little work to be worth waking threads for run on fewer threads, or on
the calling thread alone; so do the stages over empires, which are few.

## Reading the results

```
                                                 total ms           p10 - p90       p99  compute ms  vs 1 CPU  start ms
NVIDIA GeForce RTX 4050 Laptop GPU                  3.493       3.212 - 3.945     4.659       0.498       ...       158
```

| Column | Meaning |
| --- | --- |
| total ms | Median time of a tick as the host sees it: compute, readback to system memory, and submitting and waiting (with the host's events) |
| p10 - p90 | The spread of total ms: 10 % of ticks were faster than the first number, 10 % slower than the second |
| p99 | 1 % of ticks were slower than this |
| compute ms | Median time of the stages alone, from GPU timestamps. The CPU reference has nothing to read back, so for it compute and total are the same |
| vs 1 CPU | How many times faster than the CPU reference on one thread, by total ms |
| start ms | Creating the simulation, with the rules loaded from a SPIR-V cache (the compile time, done once, is printed above the table); for the CPU reference, copying the starting state |

Things to keep in mind:

- **Small worlds favour the CPU.** A tick on a GPU costs a submission and a wait, a few
  hundredths of a millisecond to a few tenths, however little work it has. In the
  `tiny` world the CPU reference wins easily. Terni pays off as worlds grow.
- **lavapipe is not the CPU reference.** lavapipe runs the same compute shaders on the
  CPU. That is what makes Terni work on machines without a usable GPU, but shaders
  written for a GPU run more slowly there than C++ written for the CPU. Workgroup
  stages with barriers are the slowest part. `--lavapipe-threads` and `--threads` with
  the same count compare the two on the same cores.
- **Total and compute differ** by the readback, the cost of submitting and waiting, and
  the host's events. Most of it is the readback: by default every pop field comes back
  every tick, 26 MiB at `medium` and 2.7 GiB at `colossal`. On a discrete GPU that
  crosses PCIe and costs more than the compute itself; on an integrated GPU, which
  shares the system's memory, it costs less. What came back is checked against the
  state after the last tick. The CPU reference has its state in system memory already,
  so it is the same in both modes.
- **Read back only what the host needs.** With `--readback ui`, only what a game's map
  and interface would show comes back, a few hundred KiB at most, and total is close to
  compute. Games that also start a tick and collect it a frame later (`begin_tick()` /
  `end_tick()`) hide most of what is left.
- **Thread counts past the physical cores** use SMT (Hyper-Threading), which adds less
  than a core. The header shows physical cores and threads.

## Beside a renderer

A game's renderer uses the same GPU as Terni. `--frame-load PERCENT` measures what the
two do to each other: every device runs twice, alone and then beside a stand-in for a
renderer. The stand-in has its own Vulkan device on the same GPU and a queue that can
draw, as a game's renderer has. From a thread of its own it submits 60 frames a second,
each with GPU work sized at the start to PERCENT of a 16.7 ms frame: compute passes
over a 32 MiB buffer, which keep the GPU's cores and memory busy as drawing would.
Terni uses its own queue, a compute-only one where the device has one.

The table gets a second row for each device (`+ frames 60 %`), and below it, for each
device, the GPU time of a frame alone and beside Terni, and how many frames missed their
16.7 ms. Both runs must end in the same state. Ticks run back to back, as in every run,
so this is the heaviest case: a game that ticks a few times a second leaves its renderer
more room. On lavapipe the stand-in runs on the CPU as well, and competes with the ticks
for cores. A device added with `--driver` is not visible to the stand-in and is skipped.

On two of the machines below (see [Reference results](#reference-results)), `medium`,
`--frame-load 60`, alone and then beside the frames.

| Machine, device, read back | Total ms | p90 | p99 | Compute ms | Frame's GPU time | Frames late |
| --- | --- | --- | --- | --- | --- | --- |
| Laptop, Radeon 760M, every pop | 2.73 → 2.83 | 3.15 → 12.68 | 3.58 → 12.88 | 1.56 → 1.54 | 10.4 → 10.6 ms | 0 of 64 |
| Laptop, RTX 4050, every pop | 3.39 → 6.45 | 3.62 → 7.15 | 3.98 → 8.10 | 0.51 → 0.51 | 10.2 → 16.3 ms | 39 of 56 |
| Laptop, Radeon 760M, `ui` | 1.67 → 1.99 | 2.13 → 11.84 | 2.44 → 12.10 | 1.57 → 1.53 | 10.3 → 10.7 ms | 0 of 51 |
| Laptop, RTX 4050, `ui` | 0.57 → 1.71 | 0.58 → 2.21 | 0.59 → 2.42 | 0.52 → 0.51 | 9.8 → 11.7 ms | 0 of 28 |
| Desktop, 7800X3D integrated Radeon, every pop | 4.54 → 14.45 | 4.61 → 14.65 | 4.71 → 14.74 | 3.68 → 13.57 | 10.7 → 10.6 ms | 0 of 97 |
| Desktop, RTX 4070 Ti, every pop | 1.35 → 3.69 | 1.59 → 3.86 | 1.73 → 4.19 | 0.16 → 0.18 | 10.5 → 14.6 ms | 23 of 40 |
| Desktop, 7800X3D integrated Radeon, `ui` | 3.78 → 13.53 | 3.82 → 13.80 | 3.91 → 13.87 | 3.68 → 13.38 | 10.7 → 10.5 ms | 0 of 83 |
| Desktop, RTX 4070 Ti, `ui` | 0.19 → 0.32 | 0.22 → 1.51 | 0.38 → 2.07 | 0.14 → 0.14 | 8.8 → 10.9 ms | 0 of 21 |

- **On an integrated GPU, a tick that meets a frame waits for it, and the frames hardly
  change.** The Radeon 760M's ticks are short, so most of them miss the frames and only
  p90 and p99 rise, to about a frame and a tick. The 7800X3D's 2-compute-unit GPU takes
  3.7 ms a tick, so nearly every tick meets a frame and takes about 14 ms; even its
  compute time rises, because the frame runs between its stages.
- **On a discrete GPU, the stages take about as long as alone, but every tick takes
  longer, and so do the frames.** With every pop read back (26 MiB a tick), ticks back to
  back push half or more of the frames past 16.7 ms on both machines. With only what the
  interface shows read back, no frame is late on either: the RTX 4070 Ti still ticks in
  0.32 ms (ticks that meet a frame take about 1.5 ms), the RTX 4050 in 1.7 ms.
- So read back only what your interface needs, and tick as often as the game needs, not
  as fast as the GPU allows. On a slow integrated GPU, expect a tick to take as long as
  a frame and a tick together. `GameSim::stage_times()` and `device_health()` measure the
  same things inside a game.

## Charts

The charts show the reference results below; the tables there hold every number in
them. Where a machine has no result for a device or a size, the chart says N/A.

### Every population tier

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="images/benchmark/tiers-time-dark.svg">
  <img alt="Time per tick on the RTX 4050 laptop at every tier from 1,000 to 100 million pops, on a logarithmic scale, for the RTX 4050 (compute alone and with every pop read back), the Radeon 760M, lavapipe and the CPU reference on 12 threads and on one. The GPU lines stay one to two orders of magnitude below the CPU lines from the medium tier up; lavapipe is N/A at giant and colossal." src="images/benchmark/tiers-time-light.svg">
</picture>

Only in the smallest world is the CPU reference faster than every GPU: a GPU tick costs a
submission and a wait, however little work it has. From a million pops up, the RTX 4050
computes a tick 59 to 61 times faster than one CPU thread, and every line rises about as
steeply as the world grows. Reading every pop back makes a tick five to seven times as
long as its compute, yet it stays ahead of all twelve threads at every size from `medium` up.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="images/benchmark/tiers-speedup-dark.svg">
  <img alt="Columns showing how many times faster than all 12 CPU threads each approach is at every tier on the RTX 4050 laptop. RTX 4050 compute rises from 1.1x at tiny to about 9x from medium up; with every pop read back it stays between 1.3x and 1.8x from medium up; the Radeon 760M reaches about 2.2x; lavapipe stays below 1x and is N/A at giant and colossal." src="images/benchmark/tiers-speedup-light.svg">
</picture>

Against all twelve CPU threads, the GPU's lead stops growing at about a million pops:
the RTX 4050 computes 9 to 9.6 times faster from there on, and 1.3 to 1.8 times faster with
every pop read back. The integrated Radeon 760M, which reads back from the memory it
shares with the CPU, is faster than the RTX 4050 from `medium` up once everything comes
back.

### Every machine and tier

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="images/benchmark/speedup-map-dark.svg">
  <img alt="Two grids, compute only and every pop read back, with a row for each GPU and a column for each tier, giving how many times faster than all CPU threads of the same machine that GPU is. Blue cells mean the GPU is faster, red that the CPU is. The RTX 4050 laptop and the desktop have results at every tier; the other machines only at medium, and the other cells are N/A." src="images/benchmark/speedup-map-light.svg">
</picture>

Each GPU against the CPU reference on all threads of its own machine. The RTX 4050
laptop and the desktop have results at every tier; the other three machines were
measured at `medium` only. The discrete GPUs compute faster from 50,000 pops up;
reading every pop back narrows their lead on Linux to 1.3 to 2.5 times from `medium` up. The
7800X3D's two-compute-unit integrated GPU is at best about as fast as its own CPU.

### The baseline on every machine

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="images/benchmark/medium-machines-dark.svg">
  <img alt="The medium world on each of five machines, and the desktop again with Windows, one row per approach: discrete GPU, integrated GPU, lavapipe, CPU reference on all threads and on one. GPU rows show compute alone and the total with every pop read back. Machines without a discrete or integrated GPU show N/A on that row." src="images/benchmark/medium-machines-light.svg">
</picture>

The medium world on every machine, one row per approach. A filled dot is the compute
alone, a ring the total with every pop read back; the line between them is the cost of
the readback.

The charts are drawn by `python3 bench/charts/make_charts.py` (it needs matplotlib) from
`bench/charts/results.csv`; `bench/charts/add_results.py` adds a machine's JSON files to
that table.

## Reference results

Each size's default ticks, on five machines with Linux and GCC 16. The first two ran
`terni_bench 2` on 8 December 2026, with Terni dc03d1e, NVIDIA driver 620.85.02 and Mesa
26.3.1. The other three, and the desktop with Windows, ran `terni_bench 1` on 18 and 19
November with an earlier Terni, NVIDIA driver 620.70 and Mesa 26.2 (RADV, the Intel driver
and lavapipe). Version 2 ends in the same state as version 1 but stores some fields in 8
and 16 bits, so its times are lower on most GPUs: compare times only within one version.
Version 3, the current one, rolls other random numbers, so its runs end in other states than
the ones below; it has no reference results yet.
The charts above show both.

- **RTX 4050 laptop**: Ryzen 5 7640HS (6 cores, 12 threads), Radeon 760M integrated GPU,
  RTX 4050 Laptop GPU. Every size. Its GPUs' times at `medium` with every pop read back
  are medians of five runs; the rest are single runs.
- **Desktop**: Ryzen 7 7800X3D (8 cores, 16 threads), its integrated Radeon GPU (2
  compute units), RTX 4070 Ti. Every size, each a single run; the RTX 4070 Ti's
  times with every pop read back vary by up to about 3% between runs.
- **RTX 3070 laptop** (version 1): Ryzen 5 5600H (6 cores, 12 threads), RTX 3070 Laptop GPU.
- **Intel laptop** (version 1): Core i5-7200U (2 cores, 4 threads, from 2016), Intel HD Graphics 620
  integrated GPU.
- **Steam Deck** (version 1): its AMD APU (4 Zen 2 cores, 8 threads, and an integrated RDNA 2 GPU with
  8 compute units), with SteamOS; built and run in an Arch Linux container (Distrobox).
- **Desktop, Windows** (version 1): the same desktop with Windows 11 (25H2), built with Visual Studio
  2022 (MSVC 19.44), NVIDIA driver 610.88 and AMD's driver 25.2.1. Every size; no
  lavapipe. Logitech, AMD and fan-control programs were running in the background.

Every run ended in the same state as every other at the same size, on every machine and
with both versions: `medium` (hash `83415c984147cf51`) on all of them, every size on the
RTX 4050 laptop and the desktop, with Linux and with Windows.

### `medium`, the baseline

Every pop read back each tick (the default):

| RTX 4050 laptop | Total ms | Compute ms | vs 1 CPU thread |
| --- | ---: | ---: | ---: |
| RTX 4050 Laptop | 3.50 | 0.50 | 8.4x |
| Radeon 760M | 2.38 | 1.53 | 12x |
| lavapipe, 12 threads | 37.9 | 35.5 | 0.8x |
| CPU reference, 1 thread | 29.5 | | 1x |
| CPU reference, 2 threads | 15.2 | | 1.9x |
| CPU reference, 4 threads | 7.97 | | 3.7x |
| CPU reference, 8 threads | 6.34 | | 4.7x |
| CPU reference, 12 threads | 4.61 | | 6.4x |

| Desktop | Total ms | Compute ms | vs 1 CPU thread |
| --- | ---: | ---: | ---: |
| RTX 4070 Ti | 1.33 | 0.16 | 21x |
| Ryzen 7800X3D integrated Radeon | 4.55 | 3.68 | 6.1x |
| lavapipe, 16 threads | 25.2 | 24.5 | 1.1x |
| CPU reference, 1 thread | 28.0 | | 1x |
| CPU reference, 2 threads | 14.2 | | 2.0x |
| CPU reference, 4 threads | 7.34 | | 3.8x |
| CPU reference, 8 threads | 3.80 | | 7.4x |
| CPU reference, 16 threads | 3.14 | | 8.9x |

| Desktop, Windows (version 1) | Total ms | Compute ms | vs 1 CPU thread |
| --- | ---: | ---: | ---: |
| RTX 4070 Ti | 1.56 | 0.16 | 22x |
| Ryzen 7800X3D integrated Radeon | 6.13 | 4.53 | 5.5x |
| CPU reference, 1 thread | 33.9 | | 1x |
| CPU reference, 2 threads | 17.4 | | 2.0x |
| CPU reference, 4 threads | 9.00 | | 3.8x |
| CPU reference, 8 threads | 6.96 | | 4.9x |
| CPU reference, 16 threads | 5.54 | | 6.1x |

| RTX 3070 laptop (version 1) | Total ms | Compute ms | vs 1 CPU thread |
| --- | ---: | ---: | ---: |
| RTX 3070 Laptop | 6.21 | 0.39 | 6.1x |
| lavapipe, 12 threads | 54.2 | 49.6 | 0.7x |
| CPU reference, 1 thread | 37.6 | | 1x |
| CPU reference, 2 threads | 19.2 | | 2.0x |
| CPU reference, 4 threads | 11.0 | | 3.4x |
| CPU reference, 8 threads | 8.22 | | 4.6x |
| CPU reference, 12 threads | 8.09 | | 4.6x |

| Intel laptop (version 1) | Total ms | Compute ms | vs 1 CPU thread |
| --- | ---: | ---: | ---: |
| Intel HD Graphics 620 | 22.1 | 17.2 | 2.6x |
| lavapipe, 4 threads | 223 | 220 | 0.3x |
| CPU reference, 1 thread | 57.5 | | 1x |
| CPU reference, 2 threads | 28.9 | | 2.0x |
| CPU reference, 4 threads | 22.2 | | 2.6x |

| Steam Deck (version 1) | Total ms | Compute ms | vs 1 CPU thread |
| --- | ---: | ---: | ---: |
| Steam Deck GPU | 3.80 | 2.60 | 12x |
| lavapipe, 8 threads | 113 | 110 | 0.4x |
| CPU reference, 1 thread | 44.9 | | 1x |
| CPU reference, 2 threads | 22.6 | | 2.0x |
| CPU reference, 4 threads | 11.8 | | 3.8x |
| CPU reference, 8 threads | 10.2 | | 4.4x |

What they show:

- **The time to read every pop back depends on the PCIe link.** The RTX 4070 Ti
  computes a tick 20 times faster than all 16 threads of the 7800X3D, and reads back at
  about 23 GB/s: with every pop read back it is still 2.4 times as fast. The RTX 4050
  reads back at about 9 GB/s, 1.3 times faster than its 12 CPU threads in all. Over five
  runs its compute took 0.44 to 0.52 ms, and its total 2.8 to 3.5 ms. The RTX 3070 Laptop
  (version 1) computes faster than the RTX 4050 (0.39 ms) but reads back at about 5.5
  GB/s, so in all it takes 6.2 ms, still 1.3 times faster than its 12 CPU threads.
- **Integrated GPUs differ widely.** The Radeon 760M (8 compute units) shares the
  system's memory, reads back cheaply, and is 1.9 times as fast as its 12 CPU threads.
  The 7800X3D's 2-compute-unit Radeon stays behind its CPU's 16 threads (4.55 against 3.14 ms
  with every pop read back). The 2016 HD Graphics 620
  computes a tick 1.3 times faster than all four CPU threads, and with every pop read
  back the two are even. The Steam Deck's GPU is 2.7 times faster than its 8 CPU threads
  with every pop read back, the largest lead of an integrated GPU here: its CPU is small,
  and reading back from shared memory costs it about 1 ms.
- **lavapipe** computes 6 to 11 times slower than the C++ on the same threads.
- **SMT helps unevenly.** From 8 to 12 threads the 5600H gains almost nothing, the
  7640HS about 40 %.

With `--readback ui` (only province unrest and empire treasuries come back), total ms
against compute ms:

| `medium`, `--readback ui` | Total ms | Compute ms |
| --- | ---: | ---: |
| RTX 4070 Ti | 0.18 | 0.14 |
| RTX 4050 Laptop | 0.56 | 0.51 |
| Radeon 760M | 1.67 | 1.57 |
| Ryzen 7800X3D integrated Radeon | 3.78 | 3.68 |
| RTX 3070 Laptop (version 1) | 0.57 | 0.42 |
| Intel HD Graphics 620 (version 1) | 17.6 | 17.2 |
| Steam Deck GPU (version 1) | 2.86 | 2.59 |

The same with `--readback ui` at every size, on the two machines measured at every size:

| Total ms, every size | RTX 4070 Ti | 7800X3D integrated Radeon | RTX 4050 Laptop | Radeon 760M |
| --- | ---: | ---: | ---: | ---: |
| `tiny` | 0.059 | 0.112 | 0.062 | 0.181 |
| `small` | 0.062 | 0.383 | 0.095 | 0.425 |
| `medium` | 0.181 | 3.78 | 0.561 | 1.67 |
| `large` | 1.22 | 17.5 | 3.79 | 8.22 |
| `huge` | 2.04 | 29.1 | 6.04 | 13.7 |
| `giant` | 9.95 | 147 | 25.6 | 61.8 |
| `colossal` | 19.4 | 291 | 50.0 | 122 |

### Every size

The two machines measured at every size; total ms with every pop read back, and the
compute ms in brackets:

| RTX 4050 laptop | RTX 4050 Laptop | Radeon 760M | lavapipe, 12 threads | CPU, 1 thread | CPU, 12 threads |
| --- | ---: | ---: | ---: | ---: | ---: |
| `tiny` | 0.065 (0.028) | 0.189 (0.101) | 0.853 | 0.029 | 0.030 |
| `small` | 0.204 (0.059) | 0.458 (0.344) | 3.89 | 1.55 | 0.234 |
| `medium` | 3.50 (0.498) | 2.38 (1.53) | 37.9 | 29.5 | 4.61 |
| `large` | 16.5 (2.89) | 12.5 (7.74) | 140 | 177 | 27.3 |
| `huge` | 25.7 (4.84) | 20.8 (13.2) | 229 | 297 | 46.3 |
| `giant` | 136 (24.5) | 100 (61.4) | N/A | 1,447 | 220 |
| `colossal` | 271 (48.9) | 198 (121) | N/A | 2,930 | 441 |

| Desktop | RTX 4070 Ti | 7800X3D integrated Radeon | lavapipe, 16 threads | CPU, 1 thread | CPU, 16 threads |
| --- | ---: | ---: | ---: | ---: | ---: |
| `tiny` | 0.053 (0.024) | 0.116 (0.047) | 0.842 | 0.027 | 0.027 |
| `small` | 0.125 (0.032) | 0.418 (0.313) | 2.91 | 1.41 | 0.235 |
| `medium` | 1.33 (0.157) | 4.55 (3.68) | 25.2 | 28.0 | 3.14 |
| `large` | 7.95 (1.09) | 22.5 (17.1) | 91.3 | 167 | 18.2 |
| `huge` | 12.4 (1.85) | 36.8 (28.6) | 148 | 283 | 31.2 |
| `giant` | 64.9 (9.56) | 187 (146) | N/A | 1,371 | 153 |
| `colossal` | 129 (19.0) | 380 (296) | N/A | 2,744 | 309 |

| Desktop, Windows (version 1) | RTX 4070 Ti | 7800X3D integrated Radeon | CPU, 1 thread | CPU, 16 threads |
| --- | ---: | ---: | ---: | ---: |
| `tiny` | 0.088 (0.030) | 0.153 (0.049) | 0.034 | 0.034 |
| `small` | 0.173 (0.039) | 0.564 (0.381) | 1.71 | 0.325 |
| `medium` | 1.56 (0.164) | 6.13 (4.53) | 33.9 | 5.54 |
| `large` | 12.2 (1.26) | 28.8 (20.4) | 210 | 29.8 |
| `huge` | 14.6 (2.13) | 48.1 (34.1) | 352 | 35.6 |
| `giant` | 71.7 (10.4) | 213 (142) | 1,674 | 175 |
| `colossal` | 142 (20.7) | 414 (275) | 3,357 | 455 |

From `large` up, a tick costs about the same per pop. Compute alone, the RTX 4050 is
59 to 61 times faster than one CPU thread and 9 to 9.6 times faster than twelve; the RTX
4070 Ti 143 to 153 times faster than one thread and 16 to 17 times faster than sixteen.
With every pop read back a tick takes five to seven times as long as its compute, and even so the
RTX 4050 stays 1.6 to 1.8 times faster than its twelve threads and the RTX 4070 Ti 2.3 to 2.5
times as fast as its sixteen. In `giant` and `colossal` pops refer to their province with
32-bit refs, and the GPUs gain less from version 2 there than at `large` and `huge`. lavapipe is N/A at `giant` and `colossal`: one pop
field is larger than the 128 MiB a buffer may have there.

The same desktop with Windows and with Linux, both with `terni_bench 1` (19 and 25
November), every pop read back:

- The RTX 4070 Ti computes as fast on both from `medium` up (within 3%). Its total is the
  same at `medium`, `huge`, `giant` and `colossal` too (about 142 ms on both at `colossal`), but
  higher with Windows at `tiny` and `small` (0.09 against 0.05 ms at `tiny`: each tick's
  submission costs more), and at `large` it alternates between about 9.3 and 12.6 ms.
- The integrated Radeon takes 15 to 17% less time with Mesa's RADV on Linux than with
  AMD's own driver on Windows from `small` to `huge` (compute alone), and 2 to 4% more at
  `giant` and `colossal`.
- The CPU reference built with MSVC is 19 to 26% slower on one thread than with GCC on
  Linux, and gains less from more threads (5.54 against 3.06 ms on sixteen at `medium`).
  That is the compiler and its standard library, not Windows: on the same machine with
  Windows, a MinGW-w64 build (GCC 16.2) takes 30.7 ms on one thread and 3.22 ms on
  sixteen at `medium`, with the GPU times unchanged.

`colossal` with `--readback ui`, every pop staying on the GPU: the RTX 4070 Ti takes
19.4 ms per tick, the RTX 4050 50.0 ms and the Radeon 760M 122 ms; with version 1, the
RTX 3070 Laptop took 25.4 ms (24.8 ms compute), the Steam Deck 161 ms and the HD Graphics
620 688 ms, after a 42-second start. All ended in the same state (hash `efd84db0206e40e3`). With every pop read
back the HD Graphics 620 is skipped: the 3 GiB of state and two 3 GiB readback buffers do
not fit in the memory it shares with the CPU (`vkAllocateMemory` fails).

## Sending in results

Results from other hardware are welcome, above all from GPUs not listed here. Run
`terni_bench --json results.json` (the `medium` world; other sizes too if you have the
time), then open an issue with the
[benchmark result template](https://github.com/ZBager/Terni/issues/new?template=benchmark-result.md)
and attach the JSON file. Besides the results, it holds the CPU and GPU names, the GPU
drivers, core counts, the operating system and its kernel version, the compiler and the
Terni commit, and nothing else about the machine.
