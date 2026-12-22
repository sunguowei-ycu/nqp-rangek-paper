# Data overview

Data are organized into **four blocks** as requested: serial, parallel,
server and k3n29. Each block has its own `README.md` describing its
conventions, data provenance and CSV column names.

| Directory | Block | Main contents |
|---|---|---|
| `serial/` | serial | Tables 8, 13, break-even recheck, $k=1$ block-depth scan |
| `parallel/` | parallel | Tables 9, 10, 12, $G_4$ speedup, plan B |
| `server/` | server | Table 11 machine comparison, server workload counters, Burnside task counts, confirmation documents |
| `k3n29/` | k3n29 | $n=29$ program, original result lines, console log, documents, independent verifier |

The full 4.65 GB $n=29$ checkpoint is distributed outside the repository as
`bak_20261218.zip`; see `k3n29/EXTERNAL_ARCHIVE.md` for the link, the
extraction code and the verification steps it enables.

## Shared conventions

- All times are wall clock (in-program `chrono`/`time=`), in seconds; thread
  counts are stated for parallel data.
- Mac: M1 Pro (10 threads); CPU server: 32 threads, AVX2.
- Strict structural-gain comparisons: both sides use the first-row half
  reflection ($\times 2$) only, no $G_4$; the engineering level uses $G_4$.
- Solution counts of the three families agree term by term with OEIS
  A000170 / A051223 / A343905 within each program's feasible range.
- CSV first row is English column names, UTF-8, comma-separated;
  **unmeasured entries are empty**: no estimates, no 0/-1 placeholders.
- Extrapolations appear only in documentation, labelled "extrapolation,
  not measured", and never enter a measured CSV column.

Full conventions: `../docs/02_conventions.md`; table-number/column mapping:
`../docs/04_data_dictionary.md`.

## Raw logs

`serial/logs/` and `parallel/logs/` contain the small raw logs behind the
paper's tables. Checkpoints from the original workspace (up to 631 MB),
binaries and temporary files are excluded by `.gitignore`. Historical absolute
paths in the original logs were rewritten as relative or neutral paths.
