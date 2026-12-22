# $k=2$: superqueen / amazon (A051223)

| File | Role | Paper table |
|---|---|---|
| `nqp_range.cpp` | unified range-$k$ counter (generic for $k\le3$) | Table 14 |
| `S2.cpp` | $k=2$ specialized build (the proposed method) | Tables 8, 9, 11, 12 |
| `verify_naive.cpp` | row-by-row backtracking, independent check (second algorithm) | Table 14; cross-family baseline notes |
| `external/nqp_superq.cpp` | **external comparison implementation**, $k=2$ comparison program for same-machine cross-version checks only | cross-version comparison logs under `data/parallel/logs/` |

Build example:

```bash
clang++ -O3 -std=c++17 -march=native -pthread -o S2 S2.cpp
SYM=0 ./S2 20 1        # strict structural level, single thread
```

Convention notes:

- For $k\ge2$ the block depth is bounded by the cross-seam window constraint
  and **cannot be shallower than the default** (a shallower depth gives wrong
  results), so no $k=1$-style depth calibration is done.
- Merging the center row (eliminating the $w$ dimension) **hurts** $k=2$
  (2.6x slower at $n=19$), so S2 keeps the original $(w,S)+G_4$ path.
  This is opposite to the $k=3$ conclusion and is one of the empirical
  reasons the paper states results separately for each $k$.
- Measurements of `S2fix` (block-depth corrected build) are in
  `../../data/parallel/logs/S2fix_k2_n25_20261207.log`; the correction is a
  2-row difference in block partition depth (`dcBlock=dcSuper+3` vs `+1`).
