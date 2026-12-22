# $k=3,n=29$ computation record

This directory holds the program, result, log, documentation and verifier of
the complete computation of $L(29)=5\,074\,330\,102\,084$, archived on
2026-12-19 as `nqp-k3-n29_github_ready_20261219.zip` and regrouped into this
repository's four-block data structure.

## File list

| Path | Contents |
|---|---|
| `src/nqp_range_prod.cpp` | production main program (unified range-$k$ counter; `RANGE=k`, checkpoint, log, built-in verify) |
| `src/ckverify.cpp` | independent verifier (64-bit file offsets, independent of the production code, read-only) |
| `n29_k3_result.txt` | original `RESULT` / `STAT` / `VERIFY` / `reconcile` lines |
| `n29_k3_console.log.gz` | console log (89.78% -> 100%) |
| `EXTERNAL_ARCHIVE.md` | link to the full 100% checkpoint backup `bak_20261218.zip` for independent re-checking |
| `k3_a343905.csv` | $k=3$ counts for $n=10\ldots29$ (marked OEIS / this work) |
| `docs/01_algorithm.md` | three-level prefix blocks, key construction, orbit reduction, reuse and counting conventions |
| `docs/02_computation.md` | machine, parameters, timeline, backup points, log explanation |
| `docs/03_results_verification.md` | three evidence chains, ckverify output, checkpoint file format |
| `docs/04_final_report.md` | paper-oriented record (with derived quantities, finalized after full ckverify read-back) |
| `docs/05_reproduce.md` | build, run, verify, self-check ladder, four known pitfalls, budget reference |

## Result and verification (quick view)

- `count=5 074 330 102 084`, `time=1 091 612.013 s`, `threads=32`,
  `tasks=290 850 304`, `complete=1`; build `prod-2025-12-05-A`,
  `dcb=21`, `dcs=18`, `ckflush=8192`.
- `ckverify` read back 100% of the checkpoint: `OK-COMPLETE`,
  `records=trusted=done=290 850 304`, `dup=0`, `oor=0`, `badblk=0`,
  `unverified=0`; `sum` equals `count` digit for digit;
  file size `4 653 604 928 = 64 + 16 x 290 850 304`.
- The built-in `verify` of the older build falsely reports `OK-PARTIAL` with
  `records=0` on checkpoints above 2 GB because of a 32-bit `ftell` overflow;
  always use `ckverify`.
- Four consistency checks plus ordinary-backtracking cross-checks of sampled
  tasks; see `docs/03_results_verification.md` and `docs/04_final_report.md`.

## Attribution (important)

- `src/nqp_range_prod.cpp` and `src/ckverify.cpp` form the **server-side
  production/verification pair** used for this computation; the framework
  programs accompanying the paper are in `../../src/`. The two groups are
  kept separate and should not be conflated.
- The window-mask lookup (WK) is a routine bitwise optimization, not a
  contribution of this paper.
- Historical absolute paths in the original documents were rewritten as
  relative or neutral paths.

## Sampled cross-check and public archive

The ordinary-backtracking cross-checks of sampled tasks have been completed
and agree with the checkpoint records. The complete 100% checkpoint backup is
published as `bak_20261218.zip` (see `EXTERNAL_ARCHIVE.md`), so that readers
can repeat the verification and extend the cross-checks to any sampling
fraction they choose; the raw per-task data are what is offered for
independent re-checking.
