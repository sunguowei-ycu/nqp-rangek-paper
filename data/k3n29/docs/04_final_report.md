# Final $k=3,n=29$ result archive (run finished 2026-12-18)

> Updated 2026-12-18 11:19: `ckverify` read back 100% of the checkpoint with
> **OK-COMPLETE**; `sum` equals the `RESULT` count digit for digit. All
> figures in this document are final after verification.

## 1. Conclusion

**The number of solutions for range-3 leprechauns at $n=29$ is
5,074,330,102,084 (about 5.074e12).**

A single continuous process ran 1,091,612 s (302.7 h, 12.6 days) on 32
threads, `complete=1`, with no FATAL/ERROR/WARN throughout. The disk side
passed full read-back verification: all 290,850,304 records trusted,
`dup=0`, `oor=0`, `badblk=0`, `unverified=0`, and `sum` identical digit for
digit to the in-memory ledger.

This is a term absent from A343905 (publicly known up to
`a(28)=379,982,087,060`), i.e. a new data point.

## 2. Full ckverify read-back (evidence, 2026-12-18 11:19)

Run on the server (Windows cmd) against the 100% written checkpoint copy:

```
ckverify.exe verify bak_20261218/ck_n29_k3.dat
VERIFY file=bak_20261218/ck_n29_k3.dat n=29 k=3 ntasks=290850304 dcb=21 dcs=18 ckflush=8192
VERIFY records=290850304 trusted=290850304 blocks=35505 done=290850304 dup=0 oor=0 badblk=0 sum=5074330102084 unverified=0
VERIFY filesize=4653604928 bytes (64 + 16*records + tail=0)
VERIFY result=OK-COMPLETE
```

All five criteria hold:

| Criterion | Measured | Expected |
|---|---|---|
| record count | `records = trusted = done = 290,850,304` | = `ntasks` |
| unverified tail | `unverified = 0` | 0 (intermediate snapshots once had 6,912 / 7,936) |
| structural anomalies | `dup=0`, `oor=0`, `badblk=0` | all 0 |
| sum of solutions | `sum = 5,074,330,102,084` | = `RESULT count` |
| file length | `4,653,604,928 = 64 + 16 x 290,850,304`, `tail=0` | strictly linear |

Block structure matches: 35,504 full blocks x 8,192 + last block 1,536
= 290,850,304.

Two attributions:

- The older build's built-in `verify` reporting `records=0 trusted=0` is a
  known indexing defect on `ck` files above 2 GB, unrelated to this case
  (the executable used here was `prod-2025-12-05-A`).
- The last `[mark]` line `done=290,847,787 / count=5,073,354,842,830`
  differs from `RESULT` by 975,259,254; `sum` now adjudicates this as
  **print lag**: the last 2,517 tasks really produced those 975 million
  solutions, so this is not a missing ledger.

## 3. Verbatim program output

```
RESULT n=29 k=3 count=5074330102084 time=1091612.013 time_total=1093932.8 threads=32
       tasks=290850304 keys=8680755627722 keysPerDoneTask=30079.96
       blk=91431149009672737 skip=91159598747015108 kskip=56148085387279
       scans=460651364441599 resumed=2260992
STAT n=29 k=3 build=prod-2025-12-05-A threads=32 dcb=21 dcs=18 ckflush=8192
     tasks_total=290850304 tasks_resume=2260992 tasks_run=288589312 complete=1
     count=5074330102084 count_base=857113396 count_session=5073472988688
     keys=8680755627722 keysPerDoneTask=30079.96
     zsupTotal=137816541060 zblkTotal=7070548405151 zsupPerTask=473.8 zblkPerTask=24309.9
     queries=2929250296878 hits=1268467324871 scans=460651364441599
     nsuper=1489703499936996 nsuperPerQuery=508.56
     nsuperHitD=1382055379417165 nsuperHitK=56148085387279
     blk=91431149009672737 covD=84632998089980272 covK=3455582165217720
     blkTest=3342568754474745 blkMaskRej=3071018491817116
     dskipPct=92.565 kskipPct=3.779 bskipPct=3.359
     fsyncCnt=70458 fsyncMs=17284.9 fsyncPct=0.002
     elapsed=1091612.0 elapsed_total=1093932.8 rateTask=264.37 rateQuery=2.683e+06
```

## 4. Derived quantities (usable directly in the paper)

| Quantity | Value | Note |
|---|---|---|
| solution count | 5,074,330,102,084 | 13.4x of $n=28$ (3.80e11) |
| solution time `time` | 1,091,612 s = **302.7 h = 12.61 days** | excludes ck creation |
| `time_total` | 1,093,932.8 s | 2,321 s more than `time`, the accumulated short resume segment on 12-05 |
| tasks | 290,850,304 (resumed 2,260,992 + this run 288,589,312) | consistent with `ntasks`, `records` |
| mean task rate | 264.37 t/s | stable throughout (snapshots 265--271) |
| mean solution rate | 4.648e6 solutions/s | count / time |
| mean solutions per task | 17,446 | count / tasks |
| keys per task | 30,079.96 | `keysPerDoneTask` |
| fsync overhead | 70,458 calls, 17,284.9 ms total | **0.002%**, so timing is not inflated by I/O |
| ck size | 290,850,304 x 16 B + 64 = 4,653,604,928 B (4.65 GB) | confirmed by ckverify |
| verification status | **OK-COMPLETE** (all 290,850,304 records) | 2026-12-18 11:19 |

Pruning efficiency (material for the paper's "why it is fast" section):
`blkMaskRej/blkTest = 3.071e15/3.343e15 = 91.9%`, overall
`dskipPct=92.565%`, query hit rate
`hits/queries = 1.268e12/2.929e12 = 43.3%`, mean `nsuperPerQuery=508.56`.

## 5. Reconciliation chains (three, all closed)

1. **Ledger self-consistency**:
   `count_base 857,113,396 + count_session 5,073,472,988,688 = 5,074,330,102,084`,
   identical to `RESULT`, with `complete=1`.
2. **Memory <-> disk (program self-check)**:
   `[ck] reconcile mem=5074330102084 file_check_rc=0`, re-summing all
   contributions in `ck` and matching the in-memory ledger digit for digit.
3. **Disk -> external independent read-back (ckverify)**: see §2,
   `sum=5,074,330,102,084`, `unverified=0`, `OK-COMPLETE`.

The in-memory ledger, the program self-check and the external read-back are
three independent layers that all agree. **The data can be finalized.**

## 6. Scale comparison (for the paper)

| $n$ | Count | Time | Cost per solution |
|---|---|---|---|
| 28 | 379,982,087,060 | 16.2 h (historical record) | 0.154 us/solution |
| 29 | 5,074,330,102,084 | 302.7 h | 0.215 us/solution |

Count grows 13.4x and time 18.7x while cost per solution rises only 1.40x --
the amortization of stored-table reuse does not deteriorate as $n$ grows.

## Appendix: files involved (relative paths)

| Item | Location / size |
|---|---|
| ck (final) | `ck_n29_k3.dat` 4,653,604,928 B, `.idx` 852,120 B (written 10:38) |
| ck backup | `bak_20261218/`, the same two files (copied 11:19) |
| console log segment | 3,592 lines (1,816 `[mark]`, 1,760 `[prog]` + RESULT/STAT/VERIFY/reconcile) |
