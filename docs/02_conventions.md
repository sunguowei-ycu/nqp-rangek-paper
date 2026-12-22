# Experimental conventions and notation

> Read this first. Almost every apparent disagreement about "break-even points"
> in the paper comes from a different convention, not from conflicting data.

## 1. Notation

| Symbol | Meaning |
|---|---|
| $n$, $M=\lfloor n/2\rfloor$ | board order, half order |
| $k$, $d$, $\Delta$ | range parameter, row distance $|i-j|$, column distance $|a_i-a_j|$ |
| $C$, $\bar C$, $w$ | column set used by the upper half and its complement; column of the middle queen for odd $n$ |
| $P$, $R$ | valid layouts of the upper and lower halves |
| $Q(n),S(n),L(n)$ | solution counts of the three families: A000170 / A051223 / A343905 |
| $D^1,D^2$ | absolute bit masks of the two diagonal families |
| $\Omega$, $\kappa$ | overlap bit interval between halves, compressed overlap key |
| $\mathrm{com}$, $\mathrm{DCB}/\mathrm{DCS}$ | common bits of block/superblock, block/superblock depth |
| $\mu$, $G_4$ | symmetry-class multiplicity, four-element symmetry group $\{e,\rho,\varphi,\rho\varphi\}$ |

## 2. Three symmetry levels (must be stated separately)

| Level | Symmetry on both sides | Use |
|---|---|---|
| **Strict structural gain** | first-row half reflection ($\times 2$) only, **no** $G_4$ (`SYM=0` in the framework) | Tables 8, 12 and break-even judgements; isolates stored-table reuse |
| **Engineering level** | framework with $G_4$, baseline still mirrored only | second column after the slash in Table 9; end-to-end speedup |
| **Plan B** | framework with $G_4$ (single thread), baseline = bitwise backtracking with first-row mirroring only | `data/parallel/planB_k3_mirror_vs_G4.csv` |

$G_4$ contributes a stable $2.35\sim2.89\times$ (theory $4\times$ minus grouping
overhead), see `data/parallel/symmetry_G4_speedup.csv`. The eight-element
dihedral group $D_4$ is not used: diagonal reflection swaps the two halves and
breaks row bisection / column complementation.

## 3. Baseline implementation quality

- Serial baselines are uniformly **constant-cost-per-node bitwise backtracking**:
  `nqp_backtrack.cpp` for $k=1$, `src/common/bit_backtrack.cpp` for $k=2,3$
  (`RANGE=k` switch, precomputed window-mask lookup). An earlier weak baseline
  that rebuilt the window mask row by row inflated the framework's gain and
  has been discarded.
- Parallel baselines are uniformly **prefix preplacement of the first $r$ rows**:
  $r=5$ for $k=1$ (`nqp_seeded_parallel` prefix mode), $r=4$ for $k=2,3$
  (`PRE=4`, WK-lookup strong implementation in `verify_naive_par.cpp`).
  For $k\ge2$ a first-row split gives too few tasks (only 11 at $n=21$) and
  poor load balance, hence 4 rows.
- The window-mask lookup (WK) is a **routine implementation optimization**,
  not a contribution of this paper; equal implementation quality on both sides
  keeps implementation differences out of the structural gain.

## 4. The three speedups

| Notion | Definition |
|---|---|
| Pure parallel gain | serial vanilla / parallel vanilla |
| Strict structural gain | parallel vanilla / framework (same machine, threads and symmetry level) |
| Total speedup | product of the two |

**Do not** divide the naive baseline's `user` time by the framework's wall-clock
`time=` (the latter is inflated by about 10x), and **do not** mix serial-level
and parallel-level baselines (the last row of Table 12 cannot be mixed with
the first three).

## 5. Timing and block depth

- All times are wall clock (in-program `chrono` / `time=`); thread count is
  stated. Mac: M1 Pro, 10 threads. CPU server: 32 threads, AVX2.
- Serial timings use the whole machine exclusively; $n\le17$ takes the median
  of 3 runs, $n\ge18$ a single run. Under sustained full load, repeat runs of
  the same parameters can differ by about $1.8\times$.
- Framework block depth for $k=1$ is calibrated per order
  (`data/serial/block_depth_scan_k1.csv`); for $k\ge2$ the depth is bounded by
  the cross-seam window constraint and **cannot be shallower than the default**
  (shallower gives wrong results), so it is not calibrated.
- Any cross-row comparison must state program version, thread count and
  cold/warm-machine state.

## 6. Gaps and extrapolation

Unmeasured entries in CSV files are left **empty**, never filled with estimates.
Extrapolations (e.g. machine hours for $n=30$, the $k=3$ preplacement baseline
for $n\ge28$) appear only in documentation, explicitly labelled
"extrapolation, not measured", and never in a measured CSV column.

## 7. Task counts and verification protocol

- Task counts follow the Burnside (Cauchy--Frobenius) fixed-point formula:
  for even $n$, $\bigl(\binom{n}{n/2}+\binom{n/2}{n/4}+2^{n/2}\bigr)/4$;
  for odd $n$,
  $\bigl(n\binom{n-1}{(n-1)/2}+\mathrm{fixC}+2^{(n-1)/2}\bigr)/4$.
  For $n=29$ this gives $290\,850\,304$; see `data/server/burnside_task_counts.csv`.
- The solution count cannot simply be divided by 4: orbit sizes are 4 or 2,
  so the sum must be weighted by the multiplicity $\mu$.
- A checkpoint file is exactly `64 + 16 x (number of tasks)` bytes; full
  read-back is done by the independent `ckverify` tool (the built-in `verify`
  of the older production build uses a 32-bit `ftell` and falsely reports
  `records=0` above 2 GB).
