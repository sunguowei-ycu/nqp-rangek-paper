# Data dictionary

## 1. The four blocks

| Directory | Scope | Machine / threads |
|---|---|---|
| `data/serial/` | single-thread strict structural level: Tables 8, 13, break-even recheck, block-depth scan | Mac M1 Pro, single thread |
| `data/parallel/` | 10-thread parallel: Tables 9, 10, 12, $G_4$ speedup, plan B | Mac M1 Pro, 10 threads |
| `data/server/` | CPU-server measurements, paired machine comparison (Table 11), workload counters, Burnside task counts | server 32 threads / AVX2 (with Mac comparison rows) |
| `data/k3n29/` | $n=29$ program, original result lines, console log, five explanatory documents, independent verifier | server 32 threads |

`data/*/logs/` holds the small raw logs behind the data. Checkpoints from the
original workspace (up to 631 MB), binaries and temporary files are excluded
by `.gitignore`. The full 4.65 GB $n=29$ checkpoint is published separately as
`bak_20261218.zip`; the link and extraction code are in
`data/k3n29/EXTERNAL_ARCHIVE.md`.

## 2. Paper table <-> CSV

| Paper table | CSV | Main columns |
|---|---|---|
| Table 8, serial timing | `data/serial/table8_serial_time.csv` | `k,n,count,baseline_s,framework_s,framework_dcb_dcs,note` |
| Table 9, parallel timing | `data/parallel/table9_parallel_time.csv` | `k,n,count,preplace_baseline_s,framework_noG4_s,framework_G4_s,speedup,note` |
| Table 10, table splicing vs. pure backtracking | `data/parallel/table10_reback.csv` | `n,splice_s,pure_backtrack_s,ratio,bt_nodes,leaf_scans` |
| Table 11, paired machine comparison | `data/server/table11_machine.csv` | `k,n,count,mac_10t_s,server_32t_s,note`; empty where not measured; both sides use the same prefix-block $+G_4$ unified program |
| Table 12, structural gain and break-even | `data/parallel/table12_turnpoint.csv` | `k,mode,baseline,framework,n_range,gain_range,turning_point` |
| Table 13, workload breakdown | `data/serial/table13_workload_breakdown.csv` | `n,dcb_dcs,leaf_scans,full_tests,block_skip_pct,test_pct` |
| Table 14, program index | `src/README.md` (not a CSV) | -- |

Supplementary tables:

| CSV | Origin and use |
|---|---|
| `data/serial/turnpoint_serial.csv` | third break-even recheck (equal-quality bitwise baseline + block-depth calibration), all measurements for $k=1,2,3$ with gain ratios |
| `data/serial/block_depth_scan_k1.csv` | $k=1$ framework block-depth scan (median of 3), explains the earlier misjudged break-even point |
| `data/parallel/symmetry_G4_speedup.csv` | six with/without-$G_4$ pairs, $G_4$ speedup $2.35\sim2.89\times$ |
| `data/parallel/planB_k3_mirror_vs_G4.csv` | plan B: $k=3$, $n=25/26$, $G_4$ framework vs. mirrored baseline, break-even at $n=26$ with 1.437x |
| `data/server/server_sweep_k1k2k3.csv` | unified build `prod-2026-12-12-A`, 57 rows of full-sequence sweep on the 32-thread server; columns `k,n,count,time_s,time_total_s,wall_s,enum_s,threads,tasks,keys_per_task,fsync_pct,complete,build,dcb,dcs,note`; $k=3$ $n=27,28$ were added in the latest batch (2026-12-22 / 2026-12-23) |
| `data/server/server_k3_workload.csv` | $k=3$ tasks/keys/blk/scans counters, including the $n=26$ cross-machine anchor |
| `data/server/burnside_task_counts.csv` | Burnside fixed-point formula checked term by term for $n=25\ldots29$ |
| `data/k3n29/k3_a343905.csv` | $k=3$ counts for $n=10\ldots29$ (marked OEIS / this work) |

## 3. Conventions

- CSV first row is the English column names; UTF-8, comma-separated, LF endings.
  **Unmeasured entries are empty**: no estimates, no 0/-1 placeholders.
- Times in seconds (s), `count` is the solution count, `gain`/`speedup` are
  ratios (strings such as `1.51x`).
- Scientific-notation values (e.g. `2.006e8`) stay as strings to avoid
  spreadsheet precision issues.
- `note` records exceptions, e.g. Table 9's $k=3,n=28$ is "independent
  reproduction by the original CPU-server build at 32 threads, not Mac data".
- Each directory's `README.md` gives the conventions, data provenance and
  column definitions for that block.

## 4. Solution-count cross-check (reference, not a separate CSV)

| $n$ | $Q(n)$ A000170 | $S(n)$ A051223 | $L(n)$ A343905 |
|---|---|---|---|
| 10 | 724 | 4 | 0 |
| 16 | 14,772,512 | 202,900 | 2 |
| 20 | 39,029,188,884 | 495,864,256 | 516 |
| 24 | -- | 2,883,202,816,808 | 13,443,944 |
| 26 | -- | -- | 2,195,838,076 |
| 28 | -- | -- | 379,982,087,060 |
| 29 | -- | -- | **5,074,330,102,084 (new in this work)** |

The full $k=3$ sequence is in `data/k3n29/k3_a343905.csv`; the $k=2$ full
sequence is recorded in `external_superq_k2_fullseq_10_24_20261206.log` and
`S2fix_k2_n25_20261207.log` under `data/parallel/logs/`.
