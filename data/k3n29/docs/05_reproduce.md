# Reproduction guide

## 1. Building on Linux / macOS

```bash
git clone https://github.com/sunguowei-ycu/nqp-rangek-paper.git && cd nqp-rangek-paper
g++ -O3 -std=c++17 -mavx2 -pthread -o nqp_range_prod data/k3n29/src/nqp_range_prod.cpp
g++ -O3 -std=c++17 -o ckverify data/k3n29/src/ckverify.cpp
```

- On machines without AVX2 drop `-mavx2`; the scalar path is used
  (`SIMD=0` explicitly disables the vector path).
- ARM machines (Apple Silicon) do not need `-mavx2`; the source has a NEON branch.
- `-pthread` is required (`std::thread`).

## 2. Building on Windows

**MSVC**

```
cl /O2 /std:c++17 /EHsc /utf-8 nqp_range_prod.cpp /Fe:nqp_range_prod.exe
cl /O2 /std:c++17 /EHsc /utf-8 ckverify.cpp /Fe:ckverify.exe
```

**zig cross-compile (produce a Windows exe on Linux/Mac, no MSVC needed)**

```bash
pip download ziglang==0.13.0 -d /tmp/z
python -c "import zipfile,glob;[zipfile.ZipFile(f).extractall('/tmp/z') for f in glob.glob('/tmp/z/*.whl')]"
/tmp/z/ziglang/zig c++ -target x86_64-windows-gnu -O3 -std=c++17 -static \
    -o nqp_range_prod.exe data/k3n29/src/nqp_range_prod.cpp
```

The shipped `nqp_range_prod.exe` (1,018,368 B, MD5
`236c5a125f680c335d7a6679d7be85be`, build `prod-2026-12-12-A`) was produced
this way; it differs from the `prod-2025-12-05-A` used for $n=29$ by an extra
build tag and optional `CKBAK` automatic backup, with identical decision logic.

## 3. Running

```
RANGE=k  nqp_range_prod <n> [threads] [ck file]
```

| Positional argument | Meaning | Default |
|---|---|---|
| n | board order | required |
| threads | number of worker threads | logical cores of the machine |
| ck file | checkpoint path (`.idx` sidecar created alongside) | `ck_<k>_<n>.dat` |

Actual $n=29$ command (server, 32 threads):

```
set RANGE=3
nqp_range_prod 29 32 ck_n29_k3.dat
```

If interrupted, rerun the same command: the program continues from the last
complete block covered by the sidecar (`tasks_resume` appears in `STAT`).

## 4. Environment variables

| Variable | Purpose | Value for $n=29$ |
|---|---|---|
| `RANGE` | family parameter $k$ | 3 |
| `DCB` / `DCS` | split depth (block/super) | 21 / 18 (also the default) |
| `CKFLUSH` | tasks per block | 8192 |
| `MARK` | `[mark]` interval in tasks (>=1024) | 16384 |
| `LOG` | append-only log file path | on (`logs/k3_n29.log`) |
| `MAXSEC` | graceful stop after N seconds | 0 (unlimited) |
| `CKBAK` | automatic backup directory (default on when `ntasks>=1e6`, `<ck>.bak`) | on, a local `bak_...` directory |
| `CKBAK_PCT` / `CKBAK_HOURS` | backup every +10% / every 24 h | 10 / 24 |
| `CKBAK_KEEP` | rolling copies to keep | 2 |
| `CKBAK_VERIFY` | verify after backup | 1 |
| `MODE` | `lin` (CAS table) / `trie` | lin |
| `SIMD` | `0` disables the vector path | 1 |
| `CKRELAX` | allow resume after dcb/dcs change | 0 |
| `CLEAN` / `FORCE` | delete ck before start / ignore lock file | 0 |
| `TRACE` / `STAT` | debug trace level | 0 |

## 5. Verification

```
ckverify verify ck_n29_k3.dat
```

| Exit code | Meaning |
|---|---|
| 0 | `OK-COMPLETE` (all task ids covered, every block checksum consistent) |
| 0 | `OK-PARTIAL` (same, but only part of the tasks -- also 0; check `done` in the output) |
| 2 | cannot open / corrupt header / missing sidecar |
| 3 | short read / block XOR or SUM disagrees with sidecar |
| 4 | duplicate task id / out-of-range task id / illegal block number |

The built-in `verify` subcommand (`nqp_range_prod verify <ck>`) is another
implementation of the same logic; see pitfall 2 in §7.

## 6. Self-check ladder (recommended order)

| Step | Command | Expected |
|---|---|---|
| 1 | `RANGE=1 ./nqp_range_prod 8` | count=92 |
| 2 | `RANGE=1 ./nqp_range_prod 10` | count=724 |
| 3 | `RANGE=1 ./nqp_range_prod 12` | count=14200 |
| 4 | `RANGE=2 ./nqp_range_prod 10` | count=4 |
| 5 | `RANGE=3 ./nqp_range_prod 16` | count=2 |
| 6 | `RANGE=3 ./nqp_range_prod 19 2 ck19.dat` | count=112, and `ckverify verify ck19.dat` = `OK-COMPLETE` |
| 7 | `RANGE=3 ./nqp_range_prod 23 32` | count=1,056,560 (a few minutes) |
| 8 | `RANGE=3 ./nqp_range_prod 29 32` | count=5,074,330,102,084 (about 302 h) |

Step 6 is the smallest case that checks "computed right" and "stored right"
together: the $n=19$ ck is 3.7 MB in 29 blocks, so any offset error shows up
immediately.

Measured on a 2-core Linux machine while organizing this repository
(`-O3`, no AVX2):

| Case | Threads | Tasks | Time | count | Verification |
|---|---|---|---|---|---|
| $k=3,n=19$ | 4 | 231,073 | 1.0 s | 112 | `OK-COMPLETE`, 29 blocks, 3,697,232 B |
| $k=3,n=22$ | 2 | 176,870 | 17.8 s | 81,324 | -- |
| $k=3,n=23$ | 2 | 4,056,746 | 269.2 s | 1,056,560 | `OK-COMPLETE`, 496 blocks, 64,908,000 B |

## 7. Four known pitfalls

1. **`copy` needs `/b`**. The ck is binary; without `/b` the Windows `copy`
   treats 0x1A as EOF and truncates it, so the backup looks successful but
   silently loses its tail.
2. **A ck above 2 GB must not use the built-in verify of
   `prod-2025-12-05-A`**. That build's `ftell` is 32-bit and overflows past
   2 GB, so it reads `records=0`, prints `OK-PARTIAL` and exits with **0** --
   `file_check_rc=0` does not mean pass. Always use `ckverify`.
3. **`CKBAK=off` does not disable automatic backup**. The source unconditionally
   treats the `CKBAK` value as a directory name, so "off" creates a directory
   called `off`. To disable, use `CKBAK_MIN=999999999999` (a threshold larger
   than the task count so it never triggers).
4. **A "frozen" screen is not a hang**. `[prog]` goes to stdout, which is
   4 KB block-buffered when redirected to a file (the source has no
   `setvbuf`; `oLog` only flushes the file handle), so the same
   `el=1860s` line can repeat for ten to twenty minutes and then jump
   several segments at once. `[mark]` goes to stderr and is real-time. Three
   liveness checks (PowerShell, run on the server):

   ```powershell
   $p=Get-Process nqp_range_prod;$a=$p.CPU;Start-Sleep 10;$p.Refresh();'{0:N1} cores' -f (($p.CPU-$a)/10)
   ```

   ```powershell
   $f='<actual log path>';'{0} B' -f (Get-Item $f).Length;Start-Sleep 60;'{0} B' -f (Get-Item $f).Length
   ```

   ```powershell
   $f='ck_n29_k3.dat';'{0} B' -f (Get-Item $f).Length;"expected 64+16 x done"
   ```

   In this run: 32.2 core-equivalents (32 threads fully loaded), log at
   8,259 B unchanged for two minutes, and ck growing by 131,072 B every 8,192
   tasks -- all three satisfied means "alive, just buffered". Small-$n$ cases
   ($k=2$ with $n\le7$, $k=3$ with $n\le9$) end with `FATAL exit 5`; this is normal.

## 8. Budget reference

| Target | Basis | Estimate (32 threads) |
|---|---|---|
| $n=28$, $k=3$ | measured, same convention | about 16.2 h |
| $n=29$, $k=3$ | measured here | 302.68 h |
| $n=30$, $k=3$ | extrapolating the $n=28\to29$ slope | 5,659 h ≈ 236 days (range 168--274 days) |

Single-point times for $n\le27$ depend on how "one task" is sized
(`DCB/DCS`) and were not re-measured point by point under a unified
convention; for exact values read the corresponding `STAT` `time`. The
recheck sweep ($k=3$ up to $n=28$) was run separately; see
`../../../data/server/server_sweep_k1k2k3.csv`.

Disk: ck size is exactly `64 + 16 x tasks`. If the $n=30$ task count grows
10--13x, a single ck is 45--60 GB and "keep 2 copies + final" needs 130--170 GB
-- the second hard constraint besides time.
