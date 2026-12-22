# $k=3$: range-3 leprechaun (A343905)

| File | Role | Paper table |
|---|---|---|
| `nqp_range_center.cpp` | unified range-$k$ counter (center row merged into the upper half for odd $n$) | Table 14 |
| `nqp_range_simd.cpp` | center-row merge + SIMD vectorization | Table 14 |
| `nqp_range_stat.cpp` | center-row merge + classification statistics | Table 14 |
| `L3.cpp` | $k=3$ specialized build (center-row merge); `SYM=0` for parallel runs without $G_4$ | Tables 8, 9, 12 |
| `L3_trie.cpp` | experimental trie with window counting (empirically refuted, §7.8) | Table 14 |
| `L3o.cpp` | original $k=3$ $(w,S)$ structure, same-machine A/B comparison | Tables 11, 14 |
| `verify_naive_par.cpp` | preplaced parallel check by row-by-row backtracking (WK lookup, `PRE=4`/`RANGE=3`) | Table 9 preplacement baseline |

Build examples:

```bash
clang++ -O3 -std=c++17 -march=native -pthread -o L3 L3.cpp
SYM=0 ./L3 24 1                      # strict structural level for Tables 8/12
env PRE=4 RANGE=3 ./verify_naive_par 24 10   # Table 9 preplacement strong baseline
```

Convention notes:

- `verify_naive_par.cpp` is unified to the WK window-mask lookup strong
  implementation, of the same quality as `../common/bit_backtrack.cpp`;
  this is a routine bitwise optimization, not a contribution.
- The $L(29)$ server computation is **not in this directory**: it used the
  production build `../../data/k3n29/src/nqp_range_prod.cpp`
  (original $(w,S)+G_4$+CKPT path, 32 threads). The reason for choosing it
  is in `../../data/k3n29/docs/01_algorithm.md` and the workload comparison
  in `../../data/server/`.
- The leaf structure is uniform across the three families: a
  $(D^1,D^2,\kappa)$ triple (24 bytes/leaf); the window constraint is lifted
  to the superblock level and not mixed into the leaf key. See §5 of the paper
  and `../../docs/01_overview.md`.
