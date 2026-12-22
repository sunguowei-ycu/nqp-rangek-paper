# Build, run and reproduce

## 1. Environment

| Item | Environment used here | General recommendation |
|---|---|---|
| Compiler | `clang++` on Apple Silicon | Linux `g++ >= 9`; MSVC or zig cross-compile on Windows |
| Options | `-O3 -std=c++17 -march=native -pthread` | drop `-mavx2` without AVX2; NEON branch on ARM |
| Parallelism | `std::thread` (**no** `-fopenmp`) | `-pthread` required |
| Server | 32 threads, AVX2 | -- |

## 2. Compiling the programs

```bash
# k=1
clang++ -O3 -std=c++17 -march=native -pthread -o nqp_backtrack src/k1_nqueens/nqp_backtrack.cpp
clang++ -O3 -std=c++17 -march=native -pthread -o nqp_fenzhi_ztree src/k1_nqueens/nqp_fenzhi_ztree.cpp
# a Makefile is also provided in the k=1 directory

# k=2 / k=3 frameworks and baselines (examples)
clang++ -O3 -std=c++17 -march=native -pthread -o S2 src/k2_superqueen/S2.cpp
clang++ -O3 -std=c++17 -march=native -pthread -o L3 src/k3_leprechaun/L3.cpp
clang++ -O3 -std=c++17 -march=native -pthread -o bit_backtrack src/common/bit_backtrack.cpp
```

Common environment variables: `RANGE=k` (family parameter), `SYM=0` (disable
$G_4$ for the strict structural level), `DCB`/`DCS` (block/superblock depth),
`PRE=4` (preplace 4 rows), `SIMD=0` (disable the vector path). Parallel
programs generally take two positional arguments: `<n> <threads>`.

## 3. Small-$n$ self-check anchors (seconds to minutes)

| Command | Expected |
|---|---|
| `RANGE=1 ./nqp_range_prod 8 / 10 / 12` | 92 / 724 / 14,200 (A000170) |
| `RANGE=2 ./nqp_range_prod 10 / 19` | 4 / 64,492,432 (A051223) |
| `RANGE=3 ./nqp_range_prod 16 / 17 / 19` | 2 / 34 / 112 (A343905) |
| `RANGE=3 ./bit_backtrack 24` | matches the $k=3,n=24$ baseline in `data/serial/table8_serial_time.csv` |
| `SYM=0 ./L3 24 1` | matches the framework value in the same table |

Within its feasible range every program reproduces the corresponding OEIS
sequence term by term; this is the minimum correctness gate.

## 4. Reproducing $k=3,n=29$

The production program and the independent verifier are in `data/k3n29/src/`
(an **external collaborative implementation**, see that directory's README).

```bash
g++ -O3 -std=c++17 -mavx2 -pthread -o nqp_range_prod data/k3n29/src/nqp_range_prod.cpp
g++ -O3 -std=c++17 -o ckverify data/k3n29/src/ckverify.cpp

RANGE=3 ./nqp_range_prod 29 32 ck_n29_k3.dat      # about 302 h / 32 threads
./ckverify verify ck_n29_k3.dat                    # expect OK-COMPLETE, sum=5074330102084
```

- Interruptible resume: keep `ck` and its sidecar `.idx` together; rerunning
  the same command continues from the last complete block.
- Always verify with `ckverify`. Full parameter list, environment-variable
  table, self-check ladder and four known pitfalls are in
  `data/k3n29/docs/05_reproduce.md`.
- Checkpoints are not committed (`.gitignore` excludes `.dat`); only the format
  description and the original `RESULT`/`STAT`/`VERIFY` lines are kept.

## 5. Suggested order for reproducing the paper's tables

1. Run the small-$n$ anchors first to confirm the programs.
2. Set the symmetry level and baseline quality as in `docs/02_conventions.md`
   (the strict structural level needs `SYM=0`).
3. Use `docs/04_data_dictionary.md` to locate the target CSV and match its
   column names against the paper's table numbers.
4. Timings depend on machine, threads and cold/warm state: reproduce the
   **trend and gain ratios**, not second-by-second equality (about 5% environmental drift).
