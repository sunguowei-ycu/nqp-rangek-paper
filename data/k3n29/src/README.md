# Programs used for the $k=3,n=29$ computation

| File | Role |
|---|---|
| `nqp_range_prod.cpp` | production main program, unified range-$k$ counter (`RANGE=k`), with checkpoint, log and built-in verify |
| `ckverify.cpp` | independent verifier, 64-bit file offsets, independent of the production code and read-only |

**Attribution**: these two programs are the server-side
production/verification pair used for the $n=29$ computation; the framework
programs accompanying the paper are in `../../../src/`. The two groups are
kept separate and should not be conflated.

Build and run: `../docs/05_reproduce.md` and
`../../../docs/03_build_and_reproduce.md`. Always verify with `ckverify`: the
built-in `verify` of the older production build falsely reports `records=0`
on checkpoints above 2 GB because of a 32-bit `ftell` overflow.
