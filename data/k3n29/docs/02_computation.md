# Computation process

## 1. Machine and parameters

| Item | Value | Source |
|---|---|---|
| OS | Windows 10.0.17763.1339 (Server 2019 kernel), single C drive | console title and `dir` |
| Machine | 2 x Xeon Silver 4510, 24 physical / 48 logical cores, 127.7 GB | machine-probe output of a contemporaneous benchmark script in the same working directory |
| Threads | 32 (`threads=32`) | `STAT` |
| Program | `nqp_range_prod.exe`, build **`prod-2025-12-05-A`** | `STAT` `build=` |
| Split parameters | `dcb=21`, `dcs=18`, `ckflush=8192` | `STAT` |
| Command line | `RANGE=3` + `nqp_range_prod 29 32 ck_n29_k3.dat` | construction of the `run_case` batch script in the package |

On the CPU model: the $n=29$ run log itself does not record the CPU model
(the `[env]` line is not in the log segment kept with this repository, see §6).
The model above comes from another / the same machine probe in the same
directory; if it differs from the actual machine, the `STAT` `threads=32` and
the timing convention are authoritative and no numerical conclusion changes.

Reason for 32 threads: consistent with this project's existing $k=3$ $n=25$
and $n=28$ measurements for horizontal comparison. The machine has 48
logical cores, but 32 threads on 24 physical cores is mild oversubscription;
more nominal cores does not mean the same convention.

## 2. Three timing conventions

| Field | Value | Meaning |
|---|---|---|
| `time` | 1,091,612.013 s | in-program pure computation timer, excluding task enumeration and checkpoint creation |
| `elapsed` | 1,091,612.0 s | same as `time` (single continuous process in this segment) |
| `time_total` | 1,093,932.8 s | accumulated including the short resume segment before the start, 2,321 s more than `time` |
| `elapsed_total` | 1,093,932.8 s | as above |
| Conversion | 1,091,612 s = **302.68 h = 12.61 days** | |

## 3. Timeline

| Time | Event | Evidence |
|---|---|---|
| about 12-05 19:00 | start (resume from old `ck`) | inferred from finish 12-18 10:38 minus `time_total`, not a direct log line |
| 12-15, about 76.5% | screen record `done=222,500,617`, ck 3,398 MB | on-site screenshot |
| 12-15 | automatic backup `bak_20261215_b`: `done=222,887,936`, 3.57 GB | `dir` + `ckverify` |
| 12-15 | automatic backup `bak_20261215_c`: `done=226,459,648`, 3.62 GB | as above |
| 12-17 07:43 | backup `bak_20261217_a`: `done=265,789,440` (91.38%), `filesize=4,252,741,696`, `unverified=6,912` | `ckverify` output |
| 12-17 15:53 | backup `bak_20261217_b`: `done=273,752,064` (94.11%), `filesize=4,380,160,064`, `unverified=7,936` | `ckverify` output |
| 12-18 10:38 | finish: `complete=1`, `count=5,074,330,102,084` | `STAT`, ck write time |
| 12-18 11:19 | 100% backup `bak_20261218` (4,653,604,928 B), then full read-back verification | `ckverify` output |

Measured rate check between two backups: 07:43 -> 15:53 is 8 h 10 m
(29,400 s) with 7,963,648 new records = **271 records/s**, matching the
overall mean of 264.37 tasks/s; the worry about "slowing in the middle"
is unfounded.

## 4. Backup strategy and checkpoints

Automatic backup is built into the program (`CKBAK` environment variables),
triggered by "every +10% completion or every 24 h", keeping 2 rolling copies
on the same disk:

| Backup | Completion | dat bytes | Records | Unstamped tail |
|---|---|---|---|---|
| `bak_20261215_b` | 76.6% | 3,566,207,040 (inferred) | 222,887,936 | -- |
| `bak_20261215_c` | 77.86% | 3,623,354,432 (inferred) | 226,459,648 | -- |
| `bak_20261217_a` | 91.38% | 4,252,741,696 | 265,796,352 | 6,912 |
| `bak_20261217_b` | 94.11% | 4,380,160,064 | 273,760,000 | 7,936 |
| `bak_20261218` (final) | 100% | 4,653,604,928 | 290,850,304 | **0** |

"Unstamped tail" means records already written to the file but not yet
covered by the sidecar; on resume these are truncated and recomputed, a
deliberate safety-side design. The final copy had its last incomplete block
stamped by `ckClose`, hence `unverified=0`, `tail=0`.

## 5. Resume and ledger split

`STAT` splits the total into two parts:

```
count      = 5,074,330,102,084
count_base =       857,113,396   (contributions already in the old ck)
count_session = 5,073,472,988,688  (computed by this process)
                 857,113,396 + 5,073,472,988,688 = 5,074,330,102,084  OK
```

Corresponding tasks: `tasks_total=290,850,304`, `tasks_resume=2,260,992`,
`tasks_run=288,589,312`. That is, 0.78% of tasks were taken over from the old
checkpoint at start and the remaining 99.22% were run continuously in this
segment, with no restart in between.

## 6. Log shipped with the repository

`n29_k3_console.log.gz` is the console output **from 89.78% to 100%**
(3,592 lines):

- 1,816 `[mark]` lines (independent counting ledger, stderr, real-time);
- 1,760 `[prog]` lines (one per 60 s, stdout, block-buffered, landed in batches);
- tail `RESULT` / `STAT` / `VERIFY` / `[ck] reconcile`, plus the wrapper
  batch script's echo of "last 10 lines".

Earlier segments (0% -> 89.78%) exist only as on-site screenshots and are not
in the repository; hence the `[env]` startup line is absent and startup
parameters are instead evidenced by the `STAT` fields
`build / dcb / dcs / ckflush / threads`.

`RESULT` appears twice with identical content because the wrapper batch
script echoed it at finalization; this is not a rerun.

## 7. Disk and size

- Final ck: `4,653,604,928 B`; sidecar 852,120 B; about 4.65 GB in total.
- At finish the C drive had 165,450,489,856 B (about 154 GB) free, with four
  historical backups on the same disk totalling about 20 GB.
- Implication for the paper: ck size is exactly `64 + 16 x number of tasks`,
  so if the task table grows 10--13x at $n=30$, a single ck is 45--60 GB and
  "keep 2 copies" would consume most of the remaining space -- a second hard
  constraint for $n=30$ besides time.
