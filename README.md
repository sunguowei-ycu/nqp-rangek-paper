# range-k Queens Family: Programs and Experimental Data for the Paper

Code, data, and the complete computation record supporting the paper
*Row Bisection with Column Complementation and Stored-Table Reuse: A Parallel
Bitwise Divide-and-Conquer Algorithm for the range-k Queens Family*.

The central new result is

$$L(29) = 5\,074\,330\,102\,084$$

for OEIS A343905 (range-3 leprechauns), previously known only through $a(28)$.
It was computed on a 32-thread AVX2 CPU server with the unified framework
(core timer `time=`: 1 091 612.013 s, about 12.63 days), and checked by
four consistency checks (full replay, partial sums, file structure, sequence
trend) plus cross-checks of sampled tasks by ordinary backtracking.
Code, raw result, console log, and the independent verifier are in `data/k3n29/`.
The complete 100% checkpoint backup `bak_20261218.zip` is shared separately
(see `data/k3n29/EXTERNAL_ARCHIVE.md`) so that readers can repeat the
verification and perform their own cross-checks on the raw per-task data.

## 1. What is in this repository

The conflict rule of the family, written positively, is

$$\text{conflict}\iff(\Delta=d)\ \vee\ (d\le k\ \wedge\ \Delta\le k),\qquad d=|i-j|,\ \Delta=|a_i-a_j|.$$

| $k$ | Family | Count | OEIS |
|---|---|---|---|
| 1 | standard $n$-queens | $Q(n)$ | A000170 |
| 2 | superqueen / amazon | $S(n)$ | A051223 |
| 3 | range-3 leprechaun | $L(n)$ | A343905 |

- **Programs** in `src/`, grouped by $k=1,2,3$, with `src/common/` for the
  cross-$k$ bitwise baseline.
- **Data** in `data/`, grouped into four blocks: serial, parallel, server,
  and the $k=3,n=29$ computation. Each block has a `README.md` describing
  its conventions, sources, and column names.

## 2. Directory layout

```
nqp-rangek-paper/
├── README.md              this file
├── LICENSE                MIT
├── CITATION.cff           citation metadata
├── ACKNOWLEDGMENTS.md     server provision and collaborators
├── .gitignore
├── docs/                  documentation
│   ├── 01_overview.md              paper, three families, contributions, results, table index
│   ├── 02_conventions.md           symmetry levels, baseline quality, speedup definitions, notation
│   ├── 03_build_and_reproduce.md   build, run, verify, reproduction steps
│   └── 04_data_dictionary.md       paper table <-> CSV <-> columns
├── src/                   programs by k
│   ├── README.md                  program index, build environment, attribution
│   ├── common/                    cross-k bitwise strong baseline
│   ├── k1_nqueens/                k=1: serial/parallel baselines, divide-and-conquer, statistics
│   ├── k2_superqueen/             k=2: generic, specialized, independent checks; external/
│   └── k3_leprechaun/             k=3: center-row merge, specialized, original, independent checks
└── data/                  data in four blocks
    ├── README.md                  data overview and shared conventions
    ├── serial/                    serial measurements (Tables 8, 13, break-even, block-depth scan)
    ├── parallel/                  parallel measurements (Tables 9, 10, 12, symmetry, plan B)
    ├── server/                    CPU-server measurements (Table 11, workload counters, confirmations)
    └── k3n29/                     n=29 code, result, log, documentation, verifier
```

## 3. Naming and language

- Directory and file names are ASCII (lowercase with underscores/hyphens).
  Chinese file names in the source archive were mangled during zip transfer,
  and non-ASCII paths are fragile for git, Windows builds, and CI; the
  original log names were ASCII-ified with a mapping in `data/serial/README.md`
  and `data/parallel/README.md`.
- CSV column names are English; UTF-8, comma-separated, LF line endings.
- Missing measurements are left **empty**: no estimates, no `-1`/`0`
  placeholders. Extrapolations appear only in documentation, explicitly
  labelled "extrapolation, not measured".

## 4. Experimental conventions (the three easiest to confuse)

Full details in `docs/02_conventions.md`.

1. **Symmetry level.** Strict structural-gain comparisons use only the
   first-row half reflection ($\times 2$) on both sides, with **no** $G_4$
   reduction (framework `SYM=0`). Engineering figures use $G_4$. Never mix them.
2. **Baseline quality.** All serial baselines are constant-cost-per-node
   bitwise backtracking (`RANGE=k`, precomputed window-mask lookup). Parallel
   baselines are prefix-preplacement parallelism ($r=5$ for $k=1$, $r=4$ for
   $k=2,3$). The window-mask lookup (WK) is a routine implementation
   optimization, not a contribution; equal implementation quality on both
   sides keeps implementation differences out of the structural gain.
3. **Three speedups.** Pure parallel gain, strict structural gain, and
   end-to-end total speedup must be stated separately. Do not divide the
   naive baseline's `user` time by the framework's wall-clock `time=`
   (the latter is inflated by about 10x).

## 5. Data provenance

- All times are wall clock (in-program `chrono` / `time=`); thread counts are
  given. Mac: M1 Pro, 10 threads. CPU server: 32 threads, AVX2.
- Solution counts agree term by term with the corresponding OEIS sequences in
  the range each program can run. For $k=3$, $n\le28$ is cross-checked by
  several implementations; $n=29$ uses the same decision rule, with
  completeness supported by full replay and four consistency checks plus
  sampled cross-checks.
- `data/*/logs/` holds the small raw logs behind the paper's tables.
  Checkpoints (up to 631 MB), binaries, and temporary files are excluded by
  `.gitignore`; the full 4.65 GB $n=29$ checkpoint is distributed as
  `bak_20261218.zip` through the link in `data/k3n29/EXTERNAL_ARCHIVE.md`.
- See `docs/04_data_dictionary.md` for the paper-table <-> CSV mapping.

## 6. Scope

This repository contains the completed work: program archiving for all three
families, structured serial/parallel/server CSVs, the $k3n29$ computation
package, documentation, the ordinary-backtracking cross-checks of sampled
tasks, and the public checkpoint archive for independent re-checking.

## 7. Authors

**Guowei Sun (孙国伟)** -- first author and **corresponding author**;
**Ali Mai (买阿丽)** -- second author.
Affiliation: Yuncheng University, Yuncheng 044000, China.
Correspondence: sunkanry@163.com.

## 8. Acknowledgments

See `ACKNOWLEDGMENTS.md`. In brief: the CPU server carrying all server-side
computations was provided by the
Shanxi Engineering Research Center of Data Intelligence Technology and Its
Application (Yuncheng 044000); algorithm suggestions by Prof. Lin Wang
(University of New Brunswick, Canada); project support by Baoli Wang
(Department of Artificial Intelligence, Yuncheng University); program-running
help by Ruidong Han and Wei Chen. Assistance with literature retrieval, program
debugging, data aggregation and document translation is acknowledged in
`ACKNOWLEDGMENTS.md`.

## 9. Citation and license

- Citation metadata: `CITATION.cff`.
- This repository contains programs and data only.
- License: MIT.
- OEIS sequences cited: A000170, A051223, A343905, A002562, A051224.
