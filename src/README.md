# Program overview (grouped by $k$)

This directory holds the sources **actually used in the paper** *A Parallel
Algorithm for the range-k Queens Problem Based on Row Bisection, Column
Complementation and Stored-Table Reuse*, as listed in the program index
(Table 14). They are grouped into $k=1,2,3$, with `common/` for the
cross-$k$ bitwise strong baseline. All sources are copies; the original
workspace files were neither deleted nor modified.

- **Platform**: Apple Silicon (10 cores),
  `clang++ -O3 -std=c++17 -march=native -pthread`; parallelism uses
  `std::thread` (no `-fopenmp`); some programs include NEON/AVX2 vector paths.
- **Conflict definition**: $(\Delta=d)\vee(d\le k\wedge\Delta\le k)$;
  $k=1,2,3$ correspond to A000170 / A051223 / A343905.
- **Correctness**: within its feasible range each program reproduces the
  corresponding OEIS sequence term by term.
- **Unified convention**: serial baselines are bitwise backtracking
  (`RANGE=k`, window-mask lookup); in every strict structural-gain comparison
  both sides use the first-row half reflection ($\times 2$) only, with no
  $G_4$ (`SYM=0` in the framework). See `../docs/02_conventions.md`.

## Directories vs. Table 14

| $k$ / group | Directory | Role |
|---|---|---|
| 1 | `k1_nqueens/` | serial/parallel baselines, divide-and-conquer core, statistics and comparisons |
| 2 | `k2_superqueen/` | generic, specialized, independent checks; `external/` is an external comparison implementation |
| 3 | `k3_leprechaun/` | center-row merge, specialized, original, independent checks |
| cross-$k$ | `common/` | serial strong baseline for $k=2,3$ (`RANGE=k`) |

## Attribution (important)

- Programs in `k1_nqueens/`, `k2_superqueen/` (except `external/`),
  `k3_leprechaun/` and `common/` are **original to this project**.
- `k2_superqueen/external/nqp_superq.cpp` is an **external comparison
  implementation** used as a $k=2$ comparison program; the data and logs
  label it `nqp_superq`. It is used only for same-machine cross-version
  comparison and is not part of the proposed method.
- The production program and the independent verifier for the $k=3,n=29$
  server computation (`data/k3n29/src/nqp_range_prod.cpp`, `ckverify.cpp`)
  are **not in this `src/` directory**; see `../data/k3n29/README.md`.
- The window-mask lookup (WK) is a routine bitwise optimization, not a
  contribution; equal implementation quality on both sides keeps
  implementation differences out of the structural gain.

## Build and run

See `../docs/03_build_and_reproduce.md`; each subdirectory's `README.md` lists
the per-file compile commands and the corresponding paper table numbers.
