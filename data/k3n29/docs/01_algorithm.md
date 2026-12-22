# Algorithm description

> This document describes the actual implementation in `src/nqp_range_prod.cpp`,
> not a general survey. Every "why it is fast" figure comes from the measured
> fields of the `STAT` line in `n29_k3_result.txt`.

## 1. Problem and the three families

Place $n$ mutually nonattacking pieces on an $n\times n$ board. For the
range-$k$ family the attack set is:

- same column;
- the two diagonals ($|\Delta\text{row}| = |\Delta\text{col}|$);
- short jumps: for row differences 1, 2, 3, all-direction jumps with column
  difference at most $K$.

At $K=1$ the jump part degenerates and the result is the standard $n$-queens
problem (A000170); $K=2$ is superqueen/amazon (queen + knight, A051223);
$K=3$ is the range-3 leprechaun (A343905). The measured values of the three
families are checked term by term in `03_results_verification.md` and `data/`.

## 2. A key reduction: replace "row order" by "middle row + two halves"

The board has only vertical-flip and horizontal-flip symmetries, and the
attack range depends only on row and column differences, so a total row
order is unnecessary. The program fixes the middle row (for even $n$ the
$M = n/2 - 1$ side, for odd $n$ it enumerates the center-row position $w$)
and cuts the board into:

- **lower half** (rows $M..1$ or $M+1..1$): enumerated bottom-up, producing a
  set of "valid lower-half layouts";
- **upper half** (rows $0..M-1$): enumerated top-down; for each valid layout,
  the program asks "how many lower-half entries can be spliced".

The two halves are coupled through the occupied columns and diagonal bits
at the middle row / seam, which is where the "cross-seam mask" comes from.

## 3. Lower-half table: ordered keys + blocks + superblocks (three-level index)

### 3.1 Keys

The only influence of a lower-half layout on the upper half is the pair of
diagonals (left-slant, right-slant) it occupies on either side of the middle
row. The program compresses these two occupancy bitmaps by column into one
integer key:

```
key = ((a1 & m1) >> lo1) << S2 | ((a2 & m2) >> lo2)
```

`a1 / a2` are the two diagonal occupancy bitmaps;
`m1 / m2 / lo1 / lo2 / S2` are determined by $n$ (source: `rawKey`,
initialization lines 1254--1261). Key width `KEYBITS = 2*S2`.

Each valid layout produced by `dfsDown` contributes one key, collected in
ascending order into `keys[]`. At $n=29$ each task produces on average
**30,080 keys** (`keysPerDoneTask`).

### 3.2 Blocks and superblocks

Keys alone are not enough: for every upper-half combination one must decide
whether the table contains a nonconflicting key, and comparing key by key is
O(number of keys). Two levels of summaries are built over the key array:

| Structure | Size | Fields | Effect |
|---|---|---|---|
| `ZBlock` | 16 B | `com` (forbidden-column bits common to all keys in the block), `beg`, `end` | if `com & upperKey == 0` outside the skip case, skip the whole block; otherwise scan keys in `[beg,end)` |
| `ZSuper` | 32 B | `com`, `b0`, `b1`, `s[3]` | merged mask of a group of blocks (about `dcBlock` of them), plus 3 seam masks for cross-seam use |

At $n=29$ each task builds on average **474 superblocks and 24,310 blocks**
(`zsupPerTask` / `zblkPerTask`).

### 3.3 Splicing query (one AND covers a whole group of blocks)

For each upper-half combination, `joinOne` compresses its two diagonals into
a key of the same width, then decides in the order
superblock -> block -> key:

```
if (S.com & auKey)          { skip whole group;  covD += blocks in group; }  // superblock mask
if (K>=2 && seam hit)        { skip whole group;  covK += blocks in group; }  // seam mask s[K-off-i]
if (zblk[b].com & auKey)    { skip single block; blkSkip++; }              // block mask
else scanKeys(keys in [beg,end))                                           // real scan
```

This is the actual form of **stored-table reuse**: the table is built once per
task and queried repeatedly by thousands of upper-half combinations, while
the three-level index compresses "obviously no spliceable key in this table"
from a key-by-key comparison to a single 64-bit AND.

### 3.4 Leaf scan

`scanKeys` performs an ordered comparison in `[beg,end)`; with AVX2 (x86) or
NEON (ARM) enabled at compile time it uses the vector version
(`scanScalar` / `scanVec`, `SIMD=0` forces scalar). An alternative `MODE=trie`
implementation (`trieIns` / `trieQ`) is retained but not used by default.

## 4. Task table and $G_4$ orbit reduction

Whole-board flips (left-right `revN`, up-down) and 180-degree rotation form
a group $G_4$ of order 4. The program takes the lexicographically smallest
representative (`enumReps`) of each equivalence class of "middle-row
position + middle-row occupancy set", and records how many symmetric copies
were folded into it (weight `wt`, 1--4). The task table thus contains only
representatives:

- $n=29$: **290,850,304 tasks** (`tasks_total`), each with a weight;
- the count is accumulated as `contrib = solutions of task x wt`
  (source line 1517), so the final count matches the unreduced definition.

`dcBlock` / `dcSuper` are split-depth parameters (21 / 18 at $n=29$); they
only affect "how large one task is", not the decision logic. On resume the
program checks these values and refuses to resume on a mismatch
(`CKRELAX=1` relaxes this).

## 5. Parallelism and count merging

- 32 threads each own a `Ctx` (key, block and superblock tables are
  thread-private); tasks are claimed from an atomic counter;
- all counters accumulate locally at task level and are **atomically merged
  only every `CKFLUSH` (default 8192) tasks** (`flushLocal`), avoiding 32
  threads contending on high-frequency counters;
- result: 302.68 h for the whole $n=29$ run, 70,458 `fsync` calls totalling
  17.3 s, i.e. **0.002%** of the time -- timing was not disturbed by I/O.

## 6. Checkpoint: main file + verification sidecar

Format details are in the appendix of `03_results_verification.md`. Key points:

- the main file only appends 16-byte `{task id, contribution}` records **in
  completion order**, unsorted;
- every 8192 records (one block) appends one
  `{block id | count<<32, XOR(task ids), SUM(contributions)}` entry to the
  `.idx` sidecar;
- resume trusts only integral blocks covered by the sidecar; unstamped tail
  records are truncated and recomputed;
- any block whose XOR/SUM disagrees is refused, never "guessed" past.

## 7. Logs and reconciliation

- `[env]`: startup parameters (build, n, k, threads, dcb/dcs, ckflush);
- `[prog]`: one line every 60 s with task progress, `rateWin`, `avg`, `eta`;
- `[mark]`: one line every `MARK` (default 16384) tasks, an **independent
  counting ledger**, written to stderr;
- `RESULT` / `STAT`: final output; `STAT`'s `count = count_base + count_session`
  is self-checking;
- `[ck] reconcile mem=<count> file_check_rc=0`: independent reconciliation
  that re-sums all records in `ck`.

Note: when stdout is redirected to a file it is block-buffered, so `[prog]`
lines land in batches; `[mark]` goes to stderr and is therefore real-time.
