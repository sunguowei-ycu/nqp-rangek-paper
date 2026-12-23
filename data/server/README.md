# Server data (CPU server, 32 threads / AVX2)

## CSV files and documents

| File | Contents | Paper table |
|---|---|---|
| `table11_machine.csv` | paired Table 11 data: `k,n,count,mac_10t_s,server_32t_s,note`, 18 rows; empty where not measured | Table 11 |
| `server_sweep_k1k2k3.csv` | unified build `prod-2026-12-12-A`, 57 rows of full-sequence sweep on the 32-thread server | §7.1, §7.5, Table 11 |
| `server_k3_workload.csv` | $k=3$ tasks/keys/blk/scans counters (Mac and server) | §7.6, workload comparison |
| `burnside_task_counts.csv` | Burnside fixed-point formula checked term by term for $n=25\ldots29$ | §7.6 |
| `L28_server_report.md` | CPU-server $L(28)$ result report | §7.6 |
| `n29_result_confirmation.md` | $L(29)$ result confirmation record (four consistency checks, convention decisions, argument outline) | §7.6 |

## Key facts

- $k=3,n=26$ is a **strict cross-machine calibration anchor**: the four
  workload counters (tasks/keys/blk/scans) are identical digit for digit in
  the two builds, so hardware and thread count are the only variables --
  server 32 threads 1281.174 s vs. Mac 10 threads 3403.502 s, i.e. 2.657x
  faster, thread ratio 3.2x, scaling efficiency 83%.
- $L(28)=379\,982\,087\,060$ was reproduced independently on the server,
  confirming Ehrenstein's 2021 value (not a new record).
- $L(29)=5\,074\,330\,102\,084$ was computed for the first time in this
  work, core timer 1 091 612.013 s (about 12.63 days), task count
  $290\,850\,304$; computation, four consistency checks and sampled
  cross-checks are in `../k3n29/` and paper §7.6.
- The full-sequence sweep of the unified build `prod-2026-12-12-A`
  (recovered 2026-12-22, completed 2026-12-23) has filled in the server
  measurements for $k=1,2,3$: $k=1$ covers $n=4\ldots23$, $k=2$
  $n=8\ldots25$, $k=3$ $n=10\ldots28$, with `complete=1` and `note=OK`
  for every row; `tasks` agrees exactly with the Burnside fixed-point
  formula. The two newest rows ($k=3,n=27$ and $n=28$, finished
  2026-12-22 and 2026-12-23) reproduce the known counts
  $28\,876\,216\,900$ and $379\,982\,087\,060$ digit for digit.
  Table 11 now has paired same-order rows; cross-machine ratios (Mac 10
  threads / server 32 threads) are $2.09\sim3.77\times$ for $k=1$,
  $1.63\sim2.75\times$ for $k=2$ and $2.38\sim2.50\times$ for $k=3$,
  an indicative calibration; only $k=3,n=26$ has the four identical
  counters that form a strict anchor.
- Table 11 is now a **paired table** (Mac 10t / server 32t columns, grouped
  by $k$); the "framework implementation" column was removed, since both
  sides use the same prefix-block $+G_4$ unified program and version
  differences do not measurably affect timing. $k=1$ lists $n=18\ldots23$,
  $k=2$ $n=20\ldots25$, $k=3$ $n=24\ldots29$. Neither side has $k=1,n=24$
  or $k=2,n=26$ measured; the Mac column for $k=3,n=28,29$ is empty (Mac not
  run). The server column of Table 11 is now taken entirely from the
  unified-build sweep: $k=3,n=27$ 23 657.562 s and $n=28$ 62 440.330 s.
  Earlier runs of the original $(w,S)+G_4$ build gave 22 545.710 s and
  58 333.975 s for the same two orders; the counts are identical digit for
  digit and the timing differences (4.9% and 7.0%) are same-machine rerun
  variation of the same order as the 6% difference at the $n=26$ anchor.
- Table 11 does not mix in public records from others; times are the core
  timer `time=` from the `RESULT` line (external wall clock for small $n$
  includes fixed checkpoint overhead).

This directory contains only **confirmed** server results; unmeasured entries
are left empty, without estimates.
