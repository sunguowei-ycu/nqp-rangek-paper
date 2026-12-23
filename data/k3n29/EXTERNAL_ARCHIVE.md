# Full checkpoint backup of the $k=3,n=29$ computation (external download)

The complete 100% checkpoint of the $L(29)$ computation is provided as a
separate archive so that readers can repeat the verification and carry out
their own cross-checks. It is too large for the repository (the checkpoint
alone is 4,653,604,928 B), so it is distributed through a Zenodo record and a
file-sharing mirror maintained by the authors.

| Item | Value |
|---|---|
| Archive | `bak_20261218.zip` |
| Zenodo DOI | [10.5281/zenodo.25552152](https://doi.org/10.5281/zenodo.25552152) |
| Zenodo record | https://zenodo.org/records/25552152 |
| Mirror link | https://pan.baidu.com/s/1H54qKA8JcZJteS5-EwfuKA |
| Extraction code | `4rxi` |
| Archive size | 1,061,463,064 B |
| md5 | `134fb62ba788af617505ab06db04d956` |
| sha256 | `aa9496bf495b4bc8f52c4060f362a1f16908f6c3a619bc1c66ece59cc5714610` |
| Contents | the final checkpoint copy `bak_20261218`, i.e. `ck_n29_k3.dat` (4,653,604,928 B) and its `.idx` sidecar (852,120 B), copied 2026-12-18 11:19 after the full read-back verification |
| Status | `ckverify` read back 100% of the file: `OK-COMPLETE`, `records=trusted=done=290850304`, `dup=0`, `oor=0`, `badblk=0`, `unverified=0`, `sum=5074330102084` |

## What the archive makes possible

The repository itself contains the production program, the independent
verifier, the original `RESULT`/`STAT`/`VERIFY` lines, the console log and the
full computation record. The external archive adds the **raw per-task
contributions**: every one of the 290,850,304 records is a pair
`(taskIdx, contribution)` in the 64+16N format documented in
`docs/03_results_verification.md`. With these records a reader can

1. repeat the full read-back on the original data:
   `ckverify verify ck_n29_k3.dat`, and check that `sum` equals
   $L(29)=5\,074\,330\,102\,084$ digit for digit;
2. draw any sample of task ids and recompute the corresponding contributions
   independently by ordinary backtracking, comparing them record by record
   with the checkpoint -- the sampled cross-check reported in the paper, which
   readers may now repeat or extend to any sampling fraction they choose;
3. examine the block structure and sidecar checksums directly, or sum the
   contributions by block to re-derive the published count.

The four consistency checks (full replay, partial sums, file structure,
sequence trend) and the ordinary-backtracking cross-checks of sampled tasks
have been completed. What is genuinely not available is a full independent
recomputation by a second program; this archive is provided so that the
material needed for such checking is in the reader's hands.

Contact for the archive and the result: Guowei Sun (corresponding author),
sunkanry@163.com.
