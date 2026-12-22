# Serial data (Mac M1 Pro, single thread)

**Convention**: both sides use the first-row half reflection ($\times 2$)
only, no $G_4$; baselines are uniformly constant-cost-per-node bitwise
backtracking (`RANGE=k`, window-mask lookup); framework block depth for $k=1$
is calibrated per order, $k\ge2$ uses the default depth. Timing uses the whole
machine exclusively; $n\le17$ takes the median of 3 runs, $n\ge18$ a single
run. See `../../docs/02_conventions.md`.

## CSV files

| File | Contents | Paper table |
|---|---|---|
| `table8_serial_time.csv` | serial timing comparison of the three families side by side (count, baseline, framework, block depth) | Table 8 |
| `turnpoint_serial.csv` | third break-even recheck, all measurements ($k=1,2,3$, with gain ratios) | first three rows of Table 12, §7.7 |
| `block_depth_scan_k1.csv` | $k=1$ framework block-depth scan (median of 3) | §5.4 / §7.7 convention notes |
| `table13_workload_breakdown.csv` | workload breakdown of the full $k=1$ problem (leaf scans, full tests, block skip rate) | Table 13 |

## Key conclusions (directly checkable from the data)

- $k=1$: breaks even at even $n=14$ (1.15x), positive for all $n\ge16$ (1.32--1.81x);
- $k=2$: negative for $n\le19$, breaks even at $n=20$ (2.00x);
- $k=3$: no break-even in the measured range $n\le24$; the gap narrows
  monotonically from 0.011 to 0.132;
- the break-even point shifts with $k$ as $14\to20\to >24$, consistent with
  "larger $k$ shrinks the baseline tree, so reuse saves less absolute work".

## logs/

`logs/` holds the raw logs of serial baselines and single-thread framework.
File names were converted to ASCII (original -> repository name):

| Original (workspace) | Name in this repository |
|---|---|
| `L3单线程对照_2425.log` | `L3_single_thread_24_25.log` |
| `S2单线程对照_2021.log` | `S2_single_thread_20_21.log` |
| `朴素回溯baseline标定_20261203晚.log` | `naive_baseline_calibration_20261203.log` |
| `朴素回溯baseline_k2连跑_20261203晚.log` | `naive_baseline_k2_20261203.log` |
| `朴素回溯baseline_k3_2425.log` | `naive_baseline_k3_24_25.log` |
| `机时标定_20261202晚.log` | `machine_time_calibration_20261202.log` |
| `冷机_L25重测.log` | `cold_start_L25_rerun.log` |

Also included are three small logs from the workspace's
`03_experimental_data/run_logs/`: `calib_light.log`, `n20_light.log`,
`results_18_20.log`.

## Data provenance

The summary documents `小n转正补测_20261215.md` (final convention),
`表8表9补测_20261216.md` and `工作量分解_k2k3补测_20261214.md` in the
workspace's `03_实验数据/汇总表/` directory; the CSVs here are structured
extracts of their measured values.
