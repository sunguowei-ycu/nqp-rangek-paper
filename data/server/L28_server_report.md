# CPU-server report for $k=3$, $L(28)$

Date: 2026-12-05. Source: the user-supplied 32-thread server log of the
original $(w,S)+G_4$ build (`[prog]` 60-second progress lines plus `RESULT`),
cross-checked against the OEIS A343905 page.

## 1. Summary

- `count = 379,982,087,060`, identical digit for digit to `a(28)` of OEIS
  A343905 (checked on the OEIS page on 2026-12-05; the value was contributed
  by Martin Ehrenstein on 2021-10-14). This is an **independent reproduction,
  not a new record**.
- Program wall clock `time = 58,333.975 s = 16 h 12 min 13.975 s`.
  Log `start 2026/12/04 10:53:50.06` -> `end 2026/12/05 03:06:05.26` gives
  16 h 12 min 15.2 s; the 1.225 s difference is process start/finalization.
- `threads=32`, `resumed=0`: a complete run from scratch; the first log line
  created the checkpoint `[ck] new ck_n28_k3.dat : tasks=10034104`.
- `blk=0` in progress lines means the progress thread did not accumulate
  that field; only the final `RESULT` gives `blk`. Not a fault.

## 2. Full RESULT fields

| Field | Value | Note |
|---|---:|---|
| n / k | 28 / 3 | $L(n)$ = A343905 |
| time | 58,333.975 s | 16.2039 h |
| threads | 32 | server original build |
| count | 379,982,087,060 | = a(28) |
| tasks | 10,034,104 | approx. C(28,14)/4 |
| keys | 855,463,728,562 | 8.555e11 |
| keysPerTask | 85,255.6 | 30.28x of $n=27$ |
| blk | 13,188,188,880,285,832 | 1.3188e16 |
| skip | 13,173,515,829,202,176 | 99.8887% of blk |
| kskip | 8,002,608,983,977 | 0.06068% of blk; server "superblock" convention |
| scans | 42,484,378,177,231 | 0.3221% of blk |
| resumed | 0 | no checkpoint resume |

`skip` includes `kskip`, so diagonal skipping
`dskip = skip - kskip = 13,165,513,220,218,199` (99.8281% of blk). The server
counts `kskip` once per superblock, so it is not directly comparable with the
per-block accounting of the local L3/L3o builds (see the workspace document
*k3 dual-build comparison*, §6).

## 3. Comparison with server $n=27$

The $n=27$ figures come from the same dual-build comparison document
(§2/§6): time 22,545.710 s, tasks 70,206,098.

| Quantity | $n=27$ | $n=28$ | Ratio |
|---|---:|---:|---:|
| time (s) | 22,545.710 | 58,333.975 | 2.587x |
| count | 28,876,216,900 | 379,982,087,060 | 13.159x |
| tasks | 70,206,098 | 10,034,104 | 0.143x (7.0x fewer) |
| keys | 197,648,239,172 | 855,463,728,562 | 4.328x |
| keysPerTask | 2,815.3 | 85,255.6 | 30.28x |
| blk | 7.331e14 | 1.3188e16 | 17.99x |
| scans | 1.0475e12 | 4.2484e13 | 40.56x |
| skip/blk | 99.698% | 99.889% | +0.191 percentage points |

**Reading**: even $n$ removes the center-row $w$ dimension, cutting tasks
7-fold; but the key table per task grows 30-fold, so per-task wall clock rises
from 0.321 ms to 5.814 ms (18.1x). Meanwhile time per scan falls from
2.152e-8 s to 1.373e-9 s (0.064x), so total wall clock grows only 2.59x.
`blk` remains the **worst attribution metric** (17.99x vs. 40.56x for scans),
consistent with the §7 conclusion.

## 4. ETA behaviour: early linear extrapolation fails again

| Progress | elapsed (s) | eta then (s) | linear total | / measured 58,334 s |
|---:|---:|---:|---:|---:|
| 1.36% | 64 | 4,611 | 4,675 s | 0.080x |
| 10.31% | 1,147 | 9,982 | 11,129 s | 0.191x |
| 50.10% | 17,272 | 17,206 | 34,478 s | 0.591x |
| 90.02% | 48,693 | 5,398 | 54,091 s | 0.927x |
| 99.82% | 58,317 | 106 | 58,423 s | 1.0015x |

- At 50% progress the linear prediction still **underestimates by 1.69x**;
  at 90% by 7.9%; it converges only after 99%.
- This is the same phenomenon as the earlier over-optimistic $L(27)$
  START=0 slice extrapolation: the **long tail of task weights** makes early
  ETA unusable for machine-time decisions.
- All `[prog]` lines have `blk=0`, so `blk` rate cannot be used for tracking;
  only the convergence of done/total and eta is informative.

## 5. Corrections to earlier predictions

1. **Task count**: the dual-build comparison (§8) predicted
   `C(28,14)/2 ≈ 2.006e7`, an **overestimate by a factor of 2**.
   The exact value after Burnside fixed-point correction is `10,034,104`:
   for even $n=28$, $m=14$,
   `tasks=(C(28,14)+C(14,7)+2^14)/4=(40,116,600+3,432+16,384)/4=10,034,104`,
   identical to `RESULT` digit for digit. The earlier `C(28,14)/4=10,029,150`
   was an approximation ignoring fixed points, not the exact formula;
   $n=26$ (2,602,198) and $n=27$ (70,206,098) are likewise given exactly by it.
2. **Wall clock**: §8 estimated 1.5--3 days; measured 0.675 days, **2.22x
   below even the lower bound**. The even-order dividend was stronger than the
   conservative $n=27\to28$ extrapolation.
3. **Mac slice**: the workspace Mac-results summary (§6) recorded a 0.1% slice
   of $L(28)$ at 172.9 s -> extrapolated 48.0 h; the server measured 16.20 h,
   2.96x faster. Same order as the 2.48--2.66x cross-machine hardware ratio
   but somewhat higher, another sign that 0.1% slices are unreliable.

## 6. Implications for $L(29)$

- For odd $n$ the Burnside formula gives exactly `290,850,304` tasks
  ($m=14$, `(29 x C(28,14)+C(14,7)+2^14)/4`), **29.0 times** $n=28$; with
  the odd-order center-row growth of keys/blk, $L(29)$ on a single 32-thread
  machine is likely in the **days-to-ten-days** range and cannot be linearly
  extrapolated from the 16.2 h of $L(28)$.
- This result does not change the conclusion that "$L(29)$ should use the
  original $(w,S)+G_4$ path": the server ran exactly that build, whose task
  granularity suits 32 threads and START/STRIDE distribution better.
- No specific machine-time promise is made; reliable calibration of $L(29)$
  still needs short slices, ETA convergence and a distributed split plan.
- **Convention note (added 2026-12-05)**: OEIS A343905 reaches only `a(28)`;
  `a(29)` is blank. If the running $L(29)$ computation passes verification
  it is a **submittable new term**, not a "reproduction".

## 7. Sources and boundaries

- The user-supplied server log (full `[prog]` progress, `RESULT`, start/end).
- OEIS A343905: <https://oeis.org/A343905>, `a(28)=379,982,087,060`,
  EXTENSIONS records `a(28) from Martin Ehrenstein, Oct 14 2021`.
- This report checks only the solution count and the in-log counters; server
  hardware model, peak memory and actual CPU-seconds were not supplied with
  the log and are not guessed.
