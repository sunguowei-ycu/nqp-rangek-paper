# Overview: paper and repository

## 1. Relation between the paper and this repository

The paper *A Parallel Algorithm for the range-k Queens Problem Based on Row
Bisection, Column Complementation and Stored-Table Reuse* presents a unified
framework covering $k=1,2,3$. This repository contains the program sources
**actually used in the paper**, the measured data behind its tables, and the
complete computation record of the frontier result $k=3,n=29$, so that every
table and every new result can be independently reproduced and checked.

- Programs correspond one by one to the "program index" (Table 14) in the paper
  appendix; programs used only for exploration or demonstration and not used
  in the paper are excluded.
- Data correspond to Tables 8--13; see `04_data_dictionary.md` for the mapping.
- The $k3n29$ computation record forms its own block, with the production
  program, original `RESULT`/`STAT`/`VERIFY` lines, console log, independent
  verifier and five explanatory documents.

## 2. The three families

Written positively, the conflict rule is
$(\Delta=d)\ \vee\ (d\le k\wedge\Delta\le k)$, where $d=|i-j|$ is the row
distance and $\Delta=|a_i-a_j|$ the column distance. Solutions are represented
as permutations, so row/column conflicts are excluded by construction.

| $k$ | Family | Count | OEIS | Measured range in this work |
|---|---|---|---|---|
| 1 | standard $n$-queens | $Q(n)$ | A000170 | serial $n=14\ldots18$; parallel up to $n=23$ |
| 2 | superqueen / amazon | $S(n)$ | A051223 | serial $n=16\ldots20$; parallel up to $n=25$ |
| 3 | range-3 leprechaun | $L(n)$ | A343905 | serial $n=20\ldots24$; parallel up to $n=28$; new server result $n=29$ |

Symmetric-solution counts (A002562 for $k=1$, A051224 for $k=2$) satisfy a
$(f+P+2R)/8$ structure; they corroborate the four-element symmetry reduction
and provide an independent checking dimension.

## 3. Main contributions and the corresponding evidence

| Contribution | Evidence in this repository |
|---|---|
| Unified range-$k$ conflict definition, cross-seam window theorem, proof that color decomposition fails for $k\ge2$ | Paper text; window-mask lookup in `src/common/bit_backtrack.cpp` |
| Row bisection with column complementation + stored-table reuse (Eq. (4), $W_{\rm bt}/W_{\rm dc}$) | Framework programs in `src/k*/`; `data/serial/turnpoint_serial.csv` |
| Bitwise key construction, three-level prefix blocking, uniform leaf key $(D^1,D^2,\kappa)$ | `src/k1_nqueens/nqp_fenzhi_ztree*.cpp`, `src/k3_leprechaun/L3*.cpp`; `data/serial/table13_workload_breakdown.csv` |
| Parallel symmetry-class tasks + $G_4$ four-element reduction, Burnside fixed-point counts | Parallel programs in `src/`; `data/server/burnside_task_counts.csv` |
| Correction of the three symmetry levels; break-even point of stored-table reuse shifts with $k$ ($14\to20\to$ parallel $n=26$) | `data/serial/turnpoint_serial.csv`, `data/parallel/table12_turnpoint.csv` |
| Independent confirmation of $L(28)$ and first computation of $L(29)=5\,074\,330\,102\,084$ with four consistency checks | `data/server/`, `data/k3n29/` |

## 4. The new result and its reliability

$L(29)$ was absent from A343905, which was publicly known up to
$a(28)=379\,982\,087\,060$. It was computed on the 32-thread server
(core timer $1\,091\,612.013$ s, about 12.63 days); the task count
$290\,850\,304$ follows exactly from the Burnside fixed-point formula.

- The decision rule was cross-checked by several independent implementations
  for $n\le28$; $n=29$ uses the same rule.
- Four consistency checks: full replay (`OK-COMPLETE`, with
  `dup/oor/badblk/unverified` all zero), partial sums, file byte structure,
  and the growth trend of the sequence.
- Sampled tasks were additionally cross-checked by **ordinary backtracking**,
  addressing the residual risk that a new order triggers a different decision path.
- Stated honestly: there is as yet **no full independent recomputation by a
  second program**. The complete 100% checkpoint backup is published (see
  `../data/k3n29/EXTERNAL_ARCHIVE.md`) so that readers can repeat the sampled
  cross-checks and extend them to any sampling fraction themselves. The same
  protocol (sampling + ordinary-backtracking cross-checks) is used in current
  OEIS frontier submissions.

Full evidence chain: `data/k3n29/docs/03_results_verification.md` and
`04_final_report.md`.

## 5. Paper table index

| Table | Contents | Data file |
|---|---|---|
| 8 | Serial timing comparison (three families side by side) | `data/serial/table8_serial_time.csv` |
| 9 | Parallel timing comparison (grouped by $k$) | `data/parallel/table9_parallel_time.csv` |
| 10 | Standard-queens table splicing vs. pure backtracking, same batch | `data/parallel/table10_reback.csv` |
| 11 | Mac vs. CPU-server machine comparison (paired table) | `data/server/table11_machine.csv` |
| 12 | Structural gain and break-even for three families (incl. parallel level) | `data/parallel/table12_turnpoint.csv` |
| 13 | Workload breakdown of the full $k=1$ problem | `data/serial/table13_workload_breakdown.csv` |
| 14 | Program index in the paper text | `src/README.md` |
