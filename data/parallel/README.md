# Parallel data (Mac M1 Pro, 10 threads)

**Convention**: baselines are uniformly preplacement of the first $r$ rows
in parallel ($r=5$ for $k=1$, $r=4$ for $k=2,3$; WK-lookup strong
implementation); the framework columns come in two levels, "without $G_4$
(`SYM=0`)" and "with $G_4$". Strict structural gain uses the without-$G_4$
level against the baseline; the engineering level uses the with-$G_4$ column.
Serial-level and parallel-level baselines differ and must not be mixed.

## CSV files

| File | Contents | Paper table |
|---|---|---|
| `table9_parallel_time.csv` | parallel timing comparison grouped by $k$ (preplacement baseline / no $G_4$ / with $G_4$ / speedup) | Table 9 |
| `table10_reback.csv` | $k=1$ table splicing vs. pure backtracking, same batch (counts agree at four orders) | Table 10 |
| `table12_turnpoint.csv` | structural gain and break-even for three families, last row is the parallel level | Table 12 |
| `symmetry_G4_speedup.csv` | six with/without-$G_4$ pairs, speedup $2.35\sim2.89\times$ | §6/§7 symmetry |
| `planB_k3_mirror_vs_G4.csv` | plan B: $k=3$, $n=25/26$, breaks even at $n=26$ with 1.437x | §7.7 |

## Key conclusions

- For $k=3$, the **parallel strict structural level** breaks even at $n=26$
  (framework without $G_4$: 11 670.984 s < preplacement baseline
  17 657.896 s, 1.51x). This does not contradict "no break-even at $n\le24$"
  in the serial level: the baselines differ and the two levels must be
  stated separately.
- The $k=3,n=27$ preplacement baseline was measured at 209 870.015 s
  (58.30 h, count 28 876 216 900 matching A343905), a ratio of 11.885x;
  extrapolating to $n\ge28$ the baseline is far slower than the framework,
  so a "preplacement overtake" is not a counterexample.
- The with-$G_4$ column for $k=3,n=28$ (58 333.975 s) is an **independent
  reproduction by the original CPU-server build at 32 threads**, not Mac
  data (see the `note` column).

## logs/

`logs/` holds the raw logs of preplacement parallelism, framework
parallelism, cross-version comparison and skip-rate breakdown: 20 files.
Names were converted to ASCII; main original-to-repository mappings:

| Original (workspace) | Name in this repository |
|---|---|
| `朴素回溯并行_16_26_20261205.log` | `naive_parallel_16_26_20261205.log` |
| `朴素回溯并行_k2_16_21_20261205.log` | `naive_parallel_k2_16_21_20261205.log` |
| `k2预放置并行_16_22_20261205.log` | `k2_preplace_parallel_16_22_20261205.log` |
| `S2专用_k2全序列_10_22_20261206.log` | `S2_k2_fullseq_10_22_20261206.log` |
| `superq_k2_fullseq_10_24_20261206.log` (workspace log with a temporary label) | `external_superq_k2_fullseq_10_24_20261206.log` |
| `S2fix块深度验证_n4_22_20261207.log` | `S2fix_blockdepth_n4_22_20261207.log` |
| `S2fix验证driver_20261207.log` | `S2fix_verify_driver_20261207.log` |
| `S2框架_n23_20261205.log` / `_n24_` | `S2_framework_n23_20261205.log` / `S2_framework_n24_20261206.log` |
| `L3专用_跳过率分解.log` / `_对拍.log` | `L3_skip_rate_breakdown.log` / `L3_crosscheck.log` |
| `L3trie_对拍/迭代对比/速度对比.log` | `L3trie_crosscheck.log` / `_iter_compare.log` / `_speed_compare.log` |
| `中心行并入_大n对比/大n正确性/对拍快速.log` | `center_merge_large_n.log` / `_correct.log` / `_crosscheck_quick.log` |
| `L3o原版_16_27.log` | `L3o_16_27.log` |

`S2fix_k2_n25_20261207.log`, `L26_full.log` and `L27_full.log` were already
ASCII in the workspace. Temporary working labels in the original names were
unified into neutral ASCII names.

