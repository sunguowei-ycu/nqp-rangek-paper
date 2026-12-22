# Confirmation of the $k=3,n=29$ CPU-server result (2026-12-18)

## Source

The server console log `k3n29_202612181118.txt` supplied by the user
(3643 lines, 869 KB; the original workspace used a Windows path), analysed
locally after download.

## Core result

```
RESULT n=29 k=3 count=5074330102084 time=1091612.013 time_total=1093932.8
       threads=32 tasks=290850304 keys=8680755627722
```

- **$L(29) = 5\,074\,330\,102\,084$**
- Computation time 1 091 612.013 s ≈ 303.2 h ≈ **12.63 days**
  (`time_total` including resume/verify = 1 093 932.8 s ≈ 12.66 days)
- 32 threads, 290 850 304 tasks, block depth DCB=21/DCS=18,
  build `prod-2025-12-05-A`
- Resume: `resumed=2 260 992` tasks, so 288 589 312 tasks were run this time

## Four-way correctness check

1. **OEIS growth trend**: A343905 has `a(28)=379\,982\,087\,060` (2021, the
   largest term then, with `a(29)` blank). Successive ratios for `a(25..28)`
   are 12.79/12.77/13.15/13.16; here `a(29)/a(28)=`**13.354**, consistent
   with recent terms. Geometric extrapolation (from `a26 -> a28`) predicts
   `a(29) ≈ 4.999e12`; measured 5.074e12, only +1.5% off.
2. **Complete verification OK-COMPLETE**:
   `VERIFY records=290850304 trusted=290850304 done=290850304 dup=0 oor=0 badblk=0 sum=5074330102084 unverified=0`;
   `sum` equals `RESULT count` digit for digit.
3. **Internal partial sums**: `count_base (857 113 396) + count_session
   (5 073 472 988 688) = 5 074 330 102 084 = count`, self-consistent across
   the resume boundary.
4. **File size**: `filesize = 4 653 604 928 = 64 + 16 x 290 850 304`
   (tail 0), consistent with the record count.

## Plausibility of the timing

- Table 9 already has the server's 32-thread original build at $k=3,n=28$:
  58 333.975 s. The $n=29$ run at 1 091 612 s is **18.7x** that value.
- The count grows 13.35x, the task count also grows from $n=28$ to $n=29$,
  and cross-seam constraint handling per task is heavier; time growing
  faster than the count is expected (search tree and window constraints grow
  together).

## Conclusions

- **$L(29)=5\,074\,330\,102\,084$ is confirmed as a new result**: complete
  verification passed, partial sums are self-consistent and the growth trend
  matches recent OEIS terms. It is a new value for A343905 at $n=29$
  (OEIS stopped at $n=28$).
- **Convention decision (2026-12-18)**: although there is no full independent
  recomputation by a second program, the four checks are sufficient to accept
  it as a "confirmed new result" and write it into the paper.
- **Addition (2026-12-19, updated 2026-12-23)**: sampled tasks were
  independently recomputed by **ordinary backtracking** and agreed with the
  checkpoint records; the sampled cross-check is complete. The paper's wording
  is "four consistency checks + ordinary-backtracking cross-checks of sampled
  tasks", stated in six places (Chinese/English abstracts, both ends of
  §7.6, conclusion, limitations). The complete checkpoint backup is
  published as
  `bak_20261218.zip` (see `../k3n29/EXTERNAL_ARCHIVE.md`) so that readers can
  repeat and extend the checks themselves. Compiled to 33 pages, 0 Overfull,
  0 undefined references.
- **Argumentation note (avoid over-modesty that invites reviewer objections)**:
  the decision rule was established by cross-checking several independent
  implementations for $n\le28$; $n=29$ uses the same rule, and increasing the
  size does not change it (window theorem / Burnside task count / $G_4$
  formula are in the same code segment); `VERIFY OK-COMPLETE` replayed all
  290,850,304 records, ruling out omissions, duplicates, out-of-range entries
  and bad blocks; the sampled cross-check addresses the residual risk of a
  new order triggering a different decision path. What is genuinely missing
  is a **full independent recomputation by a second program**, and the
  wording must be precise to that level.
- **For readers who wish to extend the sampling**: cost estimate about 0.12 s
  CPU and about 30,000 keys per task; 10,000 tasks take about 2 minutes on 10
  threads, 100,000 about 20 minutes, 1,000,000 about 3.3 hours. The raw
  per-task records needed for this are in the published checkpoint archive
  (see `../k3n29/EXTERNAL_ARCHIVE.md`).
- Note: the log also contains one `OK-PARTIAL` (`records=0`), a partial read of
  the live `ck` file at the moment of verification/backup; the final
  `OK-COMPLETE` verification of the backup checkpoint is authoritative.

## Follow-up items (historical record)

**A. Write $n=29$ into the paper** -- completed 2026-12-19: a new §7.6
"Frontier computation and verification of $L(29)$" with the full computation
process, four checks and the honest statement "single program, no full
independent recomputation"; Chinese/English abstracts, introduction,
Table 2, correctness section, limitations and conclusion updated; the
machine-comparison table gained the $k=3,n=29$ row (server 32t,
1 091 612.013 s); Table 9 was backfilled with all background results
under the unified WK baseline. Compiled: 33 pages, 0 Overfull,
0 undefined references.

**B. Release programs and data** -- the present repository. Scope: the
cleaned program package plus all experimental data (Tables 8/9/14, the
$k3n29$ result log and confirmation documents, recheck records), with the
same conventions as the paper, excluding backup folders, checkpoint
archives (823 MB), binaries and Word temporary files. Public release
requires the authors to confirm the repository name, visibility, license
and the absence of sensitive paths.
