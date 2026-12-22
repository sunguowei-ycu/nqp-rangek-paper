# Cross-$k$ common program

| File | Role | Paper table | Usage |
|---|---|---|---|
| `bit_backtrack.cpp` | constant-cost-per-node bitwise backtracking, serial strong baseline for $k=2,3$; precomputed window-mask lookup | Tables 8, 12 | `RANGE=2 ./bit_backtrack 20`, `RANGE=3 ./bit_backtrack 24` |

Build:

```bash
clang++ -O3 -std=c++17 -march=native -pthread -o bit_backtrack bit_backtrack.cpp
```

Notes:

- `RANGE=k` switches $k=1,2,3$; at $k=1$ its node counts match
  `../k1_nqueens/nqp_backtrack.cpp` point by point
  ($n=8,10,12$: 1024, 17764, 428088), verifying equal baseline quality.
- It follows a **row-by-row backtracking route** different from the main line
  (row bisection + column-set pre-enumeration + diagonal join + $G_4$
  reduction), and therefore also serves as a second independent check.
- The window-mask lookup is a routine implementation optimization, not a
  contribution of this paper.
