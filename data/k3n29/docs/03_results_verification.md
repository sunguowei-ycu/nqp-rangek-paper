# Result and verification

## 1. Final result (verbatim from `n29_k3_result.txt`)

```
RESULT count=5074330102084 time=1091612.013 time_total=1093932.8 threads=32
       tasks=290850304 tasks_total=290850304 tasks_run=288589312 tasks_resume=2260992
       blk=91431149009672737 skip=91159598747015108 kskip=56148085387279 resumed=2260992
       compression=0.00 COUNT_CHECK=0 complete=1

STAT count=5074330102084 time=1091612.013 time_total=1093932.8
     threads=32 tasks_total=290850304 tasks_run=288589312 tasks_resume=2260992
     keys=8680755627722 keysPerDoneTask=30079.96 blk=91431149009672737
     skip=91159598747015108 kskip=56148085387279 scans=460651364441599
     count_base=857113396 count_session=5073472988688
     zsupTotal=137816541060 zblkTotal=7070548405151 zsupPerTask=473.8 zblkPerTask=24309.9
     queries=2929250296878 hits=1268467324871 nsuper=1489703499936996 nsuperPerQuery=508.56
     nsuperHitD=1382055379417165 nsuperHitK=56148085387279
     covD=84632998089980272 covK=3455582165217720 blkTest=3342568754474745
     blkMask=3071018491817116 blkMaskRej=3071018491817116
     dskipPct=92.565 kskipPct=3.779 bskipPct=3.359
     fsyncCnt=70458 fsyncMs=17284.9 fsyncPct=0.002
     rateTask=264.37 rateQuery=2683382.4
     build=prod-2025-12-05-A n=29 k=3 threads=32 dcb=21 dcs=18 ckflush=8192
```

## 2. Derived quantities

| Quantity | Computation | Value |
|---|---|---|
| pure computation wall clock | 1,091,612.013 s | 302.68 h = 12.61 d |
| solution count | 5,074,330,102,084 | 5.074e12 |
| solution rate | count / time | **4.648e6 solutions/s** |
| task rate | 290,850,304 / 1,091,612 | 264.37 tasks/s |
| solutions per task | count / tasks | 17,446 |
| cost per solution | time x 32 threads / count | **215.1 ns x core** ($n=28$: 153.5, x1.402) |
| key-scan fraction | 1 - dskip - kskip - bskip | 0.297% |
| fsync fraction | fsyncMs / time | 0.002% |

"Cost per solution" uses 32 thread-seconds so it is comparable with $n=28$;
the single-thread-equivalent cost is 215.1/32 ≈ 6.72 ns/solution.

## 3. Three mutually independent evidence chains

### Chain A: ledger self-consistency

| Criterion | Value | Conclusion |
|---|---|---|
| `count = count_base + count_session` | 857,113,396 + 5,073,472,988,688 = 5,074,330,102,084 | identical to `count` digit for digit, OK |
| `tasks_total = tasks_run + tasks_resume` | 288,589,312 + 2,260,992 = 290,850,304 | OK |
| task-id coverage | `done = 290,850,304 = tasks_total` | no duplicates, no gaps, OK |
| completion flags | `complete=1`, `COUNT_CHECK=0` | main loop finished normally, OK |

The last `[mark]` ledger line reads `done=290,847,787 / count=5,073,354,842,830`,
differing from `RESULT` by 975,259,254 (0.019%). This is **print lag** (`[mark]`
prints once every 16384 tasks and the last segment was not printed), not a
missing ledger -- chain B's per-task bitmap directly disproves that.

### Chain B: full checkpoint read-back (independent tool)

At finalization, the `[ck] reconcile mem=5074330102084` line's
`file_check_rc=0` **cannot be taken as a pass**: build `prod-2025-12-05-A`
has a 32-bit `ftell` in its built-in verify, which overflows on a `ck` above
2 GB, so it reads `records=0`, prints `OK-PARTIAL` and exits 0 -- "did not
check", not "checked and fine". The real check is the external `ckverify`
(all offsets 64-bit, no shared code path with the main program):

```
ckverify verify bak_20261218/ck_n29_k3.dat
records=trusted=done=290850304 blocks=35505 dup=0 oor=0 badblk=0
sum=5074330102084 unverified=0
filesize=4653604928 (64+16*records+tail=0)
result=OK-COMPLETE
```

Five criteria hold simultaneously:

| # | Criterion | Required | Measured | Result |
|---|---|---|---|---|
| 1 | `records = trusted = done` | all equal `ntasks` | 290,850,304 / 290,850,304 / 290,850,304 | OK |
| 2 | `dup` | 0 (no duplicate task) | 0 | OK |
| 3 | `oor` | 0 (no out-of-range task id) | 0 | OK |
| 4 | `badblk` | 0 (each block XOR/SUM matches sidecar) | 0, 35,505 blocks | OK |
| 5 | `sum` | equals `RESULT count` | 5,074,330,102,084 | OK |

`unverified=0` means no "written but unstamped" tail; `tail=0` means the file
length is exactly `64 + 16 x records`.

**Why this chain is independent**: block checksums are computed on the write
side, while the read-back uses a different body of code and different offset
arithmetic. For both sides to err so that "the sum matches and task ids are
still fully covered" would amount to reproducing the entire append logic --
which rules out pure in-memory errors such as a wrong counter or duplicated
printing.

### Chain C: consistency with the known sequence

The same program matches the three public sequences term by term for
$n\le28$ ($k=1$ to $n=23$, $k=2$ to $n=25$, $k=3$ to $n=28$, see
`../k3_a343905.csv`). $n=29$ is the next point of that sequence, and the
successive ratio 13.354 lies inside the historical range of ratios
(12.73 / 12.77 / 13.15 / 13.16 / 13.35): the numerical shape does not break
the sequence's regularity.

## 4. Scale comparison with $n=28$

| Item | $n=28$ | $n=29$ | Ratio |
|---|---|---|---|
| count (A343905 `a(28)` / this work) | 379,982,087,060 | 5,074,330,102,084 | 13.354x |
| time (same 32-thread convention) | about 58,300 s (16.2 h) | 1,091,612 s (302.68 h) | about 18.7x |
| cost per solution | 153.5 ns x core | 215.1 ns x core | 1.402x |
| tasks | not recorded here | 290,850,304 | -- |

The ~5.4x by which time outgrows the count comes from the 1.402x rise in
cost per solution -- mainly longer key tables and lower cache hit rates at
larger $n$, not algorithmic degradation. This factor is a direct input to the
$n=30$ budget.

(The $n=28$ task count and ck byte size are not in this repository; if needed,
reproduce with the same build via `nqp_range_prod 28 32`.)

## 5. Further checks and the public archive

1. **Sampled cross-checks**: `ckspot` (random task-id sampling, independent
   recomputation of contributions) and ordinary-backtracking recomputation of
   sampled tasks have been performed and agree with the checkpoint records.
   The complete checkpoint backup is published as `bak_20261218.zip` (see
   `../EXTERNAL_ARCHIVE.md`), so that readers can repeat these checks and
   extend the sampling to any fraction they choose.
2. **GPU implementation comparison**: a GPU method (Yao et al.) exists in the
   literature; no same-$n$ comparison experiment was run.
3. **OEIS submission**: `a(29)` had not been submitted at the time of this
   record, so no third-party value exists.

The remaining items are external to the computation itself and do not affect
the conclusion that "this computation on this machine did not err"; what is
still missing is a full independent recomputation by a second program -- which
is why the three chains of §3 are published together with the number and with
the raw checkpoint archive.

---

## Appendix: checkpoint file format

### `ck_n29_k3.dat` (main file)

```
offset 0          64 B header, eight u64:
                     [0] magic   0x4E5150434B303032   = "NQPCK002"
                     [1] n       board order          29
                     [2] k       range-k             3
                     [3] ntasks  total tasks         290,850,304
                     [4] dcb     block split depth   21
                     [5] dcs     super split depth  18
                     [6] ckflush tasks per block    8,192
                     [7] cumulative run milliseconds
offset 64 + 16*i    i-th record (appended in completion order, unsorted):
                     u64 taskIdx        task id (index in the G4 orbit representative table)
                     u64 contribution  solutions of the task x orbit weight
```

- File length is always `64 + 16 x (records written)`, finalized at
  `64 + 16 x 290,850,304 = 4,653,604,928` for $n=29$.
- There is **no** independent "task completed" flag in the file; completion
  is inferred only from sidecar stamping plus a task-id bitmap.
- Because records are written in completion order they are out of order -- the
  reason a full read-back is required instead of reading only the tail.

### `ck_n29_k3.dat.idx` (verification sidecar)

```
no file header, pure array, 24 B per entry = three u64:
  e0 = blockNo | (count << 32)   block number (low 32 bits) + records in block
                                 (high 32 bits, 0 means a full ckflush block)
  e1 = XOR(taskIdx)              xor of all task ids in the block
  e2 = SUM(contribution)         sum of all contributions in the block (u64 wraparound)
```

- A block is `ckflush = 8,192` records; block i covers exactly
  `[i*8192, (i+1)*8192)` of the records.
- Final $n=29$: 35,504 full blocks (8,192 records) + 1,536 in the last block
  = **35,505 blocks**, `35,505 x 24 = 852,120 B`.
- Write order: `fflush + _commit` on dat, then idx append + `_commit`, then
  update the cumulative milliseconds in the header -- a crash loses at most
  the last unstamped block, and resume truncates and recomputes from there.
- Verification: `fread` records block by block, recompute XOR and SUM, compare
  with the sidecar, and mark `taskIdx` occurrences in a bitmap to derive
  `dup / oor / done`. Only if both ends pass can `OK-COMPLETE` be reported.
