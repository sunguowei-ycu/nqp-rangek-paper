# $k=1$: standard $n$-queens (A000170)

| File | Role | Paper table |
|---|---|---|
| `nqp_backtrack.cpp` | bitwise backtracking, serial baseline | Tables 8, 12 |
| `nqp_backtrack_parallel.cpp` | first-row preplacement + dynamic claiming, parallel baseline comparison | Table 9 (comparison) |
| `nqp_seeded_parallel.cpp` | preplacement of the first $r$ rows (prefix / column-set mode); $r=5$ is the Table 9 baseline | Table 9 |
| `nqp_fenzhi_ztree.cpp` | natural prefix blocking (serial), the proposed method | Tables 8, 12 |
| `nqp_fenzhi_ztree_parallel.cpp` | natural prefix blocking (parallel), the proposed method | Tables 9, 11 |
| `nqp_fenzhi_ztree_parallel_stats.cpp` | workload breakdown / table-size statistics | Table 13 |
| `nqp_reback.cpp` | table splicing vs. pure backtracking, same batch | Table 10 |
| `Makefile` | build script from the original program package | -- |

Build example:

```bash
clang++ -O3 -std=c++17 -march=native -pthread -o nqp_fenzhi_ztree nqp_fenzhi_ztree.cpp
# or: make
```

Convention notes:

- The strict structural level needs `SYM=0` and per-order calibration of
  `DCB/DCS` (see `../../data/serial/block_depth_scan_k1.csv`); the default
  $\mathrm{DCB}=d_{\rm start}+3$ slows it by $30\%\sim35\%$ and caused the
  earlier misjudgement that the break-even point was near $n\approx16$.
- The Table 9 baseline uses the $r=5$ prefix-preplacement measurements from
  the earlier standard $n$-queens work.
