# External comparison implementation

| File | Origin and use |
|---|---|
| `nqp_superq.cpp` | external comparison implementation, $k=2$ comparison program, labelled `nqp_superq` in the data and logs; used only for same-machine cross-version comparison |

- It is **not the proposed method** and is not counted among the original
  programs in the paper's program index (Table 14). It is included so that the
  external comparison timings in `data/parallel/logs/` can be reproduced.
- It has a hard limit $n\le24$; $k=2$ data for $n\ge25$ come from this
  project's `S2fix` path.
