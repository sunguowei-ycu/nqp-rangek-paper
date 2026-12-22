// ============================================================
// nqp_fenzhi_ztree_parallel.cpp — 前缀自然分块(免排序 zone)·并行
//
// = nqp_fenzhi_ztree.cpp 的内核(DFS 内固定深度切块 + 四层判定)
//   + nqp_fenzhi_bitops_parallel.cpp 的任务框架
//   (以列组合为任务单位, 原子下标动态领取, 负载均衡)。
// 每线程持有自己的下半表/块表/统计量, 无锁无共享写。
//
// 编译: clang++ -O3 -std=c++17 -o nqp_fenzhi_ztree_parallel nqp_fenzhi_ztree_parallel.cpp
// 运行: ./nqp_fenzhi_ztree_parallel <n> [线程数]   (4<=n<=24)
//       环境变量 DCB/DCS 同串行版
// ============================================================
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#include <thread>
#include <atomic>
#include <chrono>
using namespace std;
typedef uint64_t u64;
typedef uint32_t u32;

static int N, M, FULLMASK;
static u64 m1, m2;
static int lo1, lo2, S2;
static int dcSuper, dcBlock;

struct ZBlock { u64 com; u32 beg, end; };   // 16B/块
struct ZSuper { u64 com; u32 b0, b1;  };    // 16B/超块

struct Ctx {
    vector<u64> down1, down2, zkey;      // 下半布局: 绝对 D1/D2 掩码 + 8B 重叠键
    vector<u64> up1, up2;                // 上半布局(先枚举存储)
    vector<ZBlock> zblk;
    vector<ZSuper> zsup;
    u64 checks = 0, scan = 0, blk = 0, blkSkip = 0, sumL = 0;
    u64 cnt = 0;
};

static inline u64 rawKey(u64 a1, u64 a2)
{
    return (((a1 & m1) >> lo1) << S2) | ((a2 & m2) >> lo2);
}

// ---------- 下半棋盘: 位运算回溯 + 深度自然分块 ----------
static void dfsDown(Ctx &ctx, int row, int colMask, int ld, int rd, int allowed,
                    u64 a1, u64 a2)
{
    if (row == dcSuper) {
        ctx.zsup.push_back({ rawKey(a1, a2), (u32)ctx.zblk.size(), 0 });
        int avail = allowed & ~(colMask | ld | rd);
        while (avail) {
            int bit = avail & (-avail); avail ^= bit;
            int c = __builtin_ctz(bit);
            dfsDown(ctx, row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1,
                    allowed,
                    a1 | (1ull << (row - c + N - 1)),
                    a2 | (1ull << (row + c)));
        }
        ctx.zsup.back().b1 = (u32)ctx.zblk.size();
        return;
    }
    if (row == dcBlock) {
        ctx.zblk.push_back({ rawKey(a1, a2), (u32)ctx.down1.size(), 0 });
        int avail = allowed & ~(colMask | ld | rd);
        while (avail) {
            int bit = avail & (-avail); avail ^= bit;
            int c = __builtin_ctz(bit);
            dfsDown(ctx, row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1,
                    allowed,
                    a1 | (1ull << (row - c + N - 1)),
                    a2 | (1ull << (row + c)));
        }
        ctx.zblk.back().end = (u32)ctx.down1.size();
        return;
    }
    if (row == N) {
        ctx.down1.push_back(a1);
        ctx.down2.push_back(a2);
        ctx.zkey.push_back(rawKey(a1, a2));
        return;
    }
    int avail = allowed & ~(colMask | ld | rd);
    while (avail) {
        int bit = avail & (-avail); avail ^= bit;
        int c = __builtin_ctz(bit);
        dfsDown(ctx, row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1,
                allowed,
                a1 | (1ull << (row - c + N - 1)),
                a2 | (1ull << (row + c)));
    }
}

// ---------- 上半棋盘: 枚举并存储(叶子处先过中间皇后冲突) ----------
static void collectUp(Ctx &ctx, int row, int rowEnd, int colMask, int ld, int rd,
                      int allowed, u64 a1, u64 a2, u64 base1, u64 base2)
{
    if (row == rowEnd) {
        if ((a1 & base1) | (a2 & base2)) return;
        ctx.up1.push_back(a1);
        ctx.up2.push_back(a2);
        return;
    }
    int avail = allowed & ~(colMask | ld | rd);
    while (avail) {
        int bit = avail & (-avail); avail ^= bit;
        int c = __builtin_ctz(bit);
        collectUp(ctx, row + 1, rowEnd, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1,
                  allowed,
                  a1 | (1ull << (row - c + N - 1)),
                  a2 | (1ull << (row + c)), base1, base2);
    }
}

// ---------- 单个上半布局的拼接 ----------
static inline u64 joinOne(Ctx &ctx, u64 a1, u64 a2)
{
    u64 auKey = rawKey(a1, a2);
    u64 local = 0;
    const ZSuper *zs = ctx.zsup.data();
    const ZBlock *zb = ctx.zblk.data();
    const u64 *zk = ctx.zkey.data();
    const u64 *D1 = ctx.down1.data(), *D2 = ctx.down2.data();
    for (size_t sp = 0; sp < ctx.zsup.size(); sp++) {
        if (zs[sp].com & auKey) {
            ctx.blk += zs[sp].b1 - zs[sp].b0;
            ctx.blkSkip += zs[sp].b1 - zs[sp].b0;
            continue;
        }
        for (u32 b = zs[sp].b0; b < zs[sp].b1; b++) {
            ++ctx.blk;
            if (zb[b].com & auKey) { ++ctx.blkSkip; continue; }
            const u32 e0 = zb[b].end;
            for (u32 t = zb[b].beg; t < e0; t++) {
                ++ctx.scan;
                if (zk[t] & auKey) continue;
                ++ctx.checks;
                local += (((a1 & D1[t]) | (a2 & D2[t])) == 0);
            }
        }
    }
    return local;
}

// ---------- 偶皇后: 上半列集 S(必含列0), 下半列集为其补集 ----------
static void solveEven(Ctx &ctx, u64 Smask)
{
    int Lmask = (int)(FULLMASK ^ Smask);
    ctx.down1.clear(); ctx.down2.clear(); ctx.zkey.clear();
    ctx.zblk.clear(); ctx.zsup.clear();
    dfsDown(ctx, M, 0, 0, 0, Lmask, 0, 0);
    ctx.sumL += ctx.down1.size();
    ctx.up1.clear(); ctx.up2.clear();
    collectUp(ctx, 0, M, 0, 0, 0, (int)Smask, 0, 0, 0, 0);
    u64 cnt = 0;
    for (size_t i = 0; i < ctx.up1.size(); i++)
        cnt += joinOne(ctx, ctx.up1[i], ctx.up2[i]);
    ctx.cnt = cnt;
}

// ---------- 奇皇后: 中间行皇后在列 w, 上半列集 S ----------
static void solveOdd(Ctx &ctx, int w, u64 Smask)
{
    u64 base1 = 1ull << (M - w + N - 1);
    u64 base2 = 1ull << (M + w);
    int Lmask = (int)(FULLMASK ^ Smask ^ (1ull << w));
    ctx.down1.clear(); ctx.down2.clear(); ctx.zkey.clear();
    ctx.zblk.clear(); ctx.zsup.clear();
    // 中间皇后的列与对角线并入初始剪枝: 冲突布局根本不生成
    dfsDown(ctx, M + 1, (1 << w), (1 << w) << 1, (1 << w) >> 1, Lmask, 0, 0);
    ctx.sumL += ctx.down1.size();
    ctx.up1.clear(); ctx.up2.clear();
    collectUp(ctx, 0, M, 0, 0, 0, (int)Smask, 0, 0, base1, base2);
    u64 cnt = 0;
    for (size_t i = 0; i < ctx.up1.size(); i++)
        cnt += joinOne(ctx, ctx.up1[i], ctx.up2[i]);
    ctx.cnt = cnt;
}

// ============================================================
// 对称群 G4 = {id, C(左右镜像), R(上下反射=列集取补), RC(180° 旋转)}
//   轨道约化: 每轨道算一次, 权重 = 轨道大小(自对称稳定子自动降权)
// ============================================================
static inline u64 revN(u64 x)
{
    u64 r = 0;
    for (int i = 0; i < N; i++) if ((x >> i) & 1) r |= 1ull << (N - 1 - i);
    return r;
}

struct Task { int w; u64 Smask; int wt; };   // w=-1: 偶皇后

static vector<Task> enumReps()
{
    vector<Task> reps;
    if ((N & 1) == 0) {
        u64 S = (1ull << M) - 1;
        const u64 lim = 1ull << N;
        while (S < lim) {
            u64 c  = (u64)FULLMASK ^ S;
            u64 mS = revN(S), mC = revN(c);
            u64 best = S;
            if (c  < best) best = c;
            if (mS < best) best = mS;
            if (mC < best) best = mC;
            if (S == best) {
                int wt = 1;
                if (c  != S) wt++;
                if (mS != S && mS != c) wt++;
                if (mC != S && mC != c && mC != mS) wt++;
                reps.push_back({ -1, S, wt });
            }
            u64 t = S | (S - 1);
            S = (t + 1) | (((~t & -~t) - 1) >> (__builtin_ctzll(S) + 1));
        }
    } else {
        const u64 limC = 1ull << (N - 1);
        for (int w = 0; w < N; w++) {
            u64 T = (u64)FULLMASK ^ (1ull << w);
            u64 Sc = (1ull << M) - 1;
            while (Sc < limC) {
                u64 S = 0, t = Sc;
                while (t) { int i = __builtin_ctzll(t); t &= t - 1; S |= 1ull << (i < w ? i : i + 1); }
                u64 k0  = ((u64)w << 32) | S;
                u64 kR  = ((u64)w << 32) | (T ^ S);
                int wC  = N - 1 - w;
                u64 kC  = ((u64)wC << 32) | revN(S);
                u64 kRC = ((u64)wC << 32) | revN(T ^ S);
                u64 best = k0;
                if (kR  < best) best = kR;
                if (kC  < best) best = kC;
                if (kRC < best) best = kRC;
                if (k0 == best) {
                    int wt = 1;
                    if (kR  != k0) wt++;
                    if (kC  != k0 && kC  != kR) wt++;
                    if (kRC != k0 && kRC != kR && kRC != kC) wt++;
                    reps.push_back({ w, S, wt });
                }
                u64 tt = Sc | (Sc - 1);
                Sc = (tt + 1) | (((~tt & -~tt) - 1) >> (__builtin_ctzll(Sc) + 1));
            }
        }
    }
    return reps;
}


static void solveTask(Task t, Ctx &ctx)
{
    if (t.w < 0) solveEven(ctx, t.Smask);
    else         solveOdd(ctx, t.w, t.Smask);
}

static void genCombos(int start, int need, u64 cur, vector<u64> &out)
{
    if (need == 0) { out.push_back(cur); return; }
    if (N - start < need) return;
    for (int c = start; c <= N - need; c++)
        genCombos(c + 1, need - 1, cur | (1ull << c), out);
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s <n> [threads]  (4<=n<=24)\n", argv[0]); return 1; }
    N = atoi(argv[1]);
    if (N < 4 || N > 24) { fprintf(stderr, "n must be in [4,24]\n"); return 1; }
    FULLMASK = (1 << N) - 1;
    M = N / 2;

    int lo, hi;
    if ((N & 1) == 0) { lo = M;     hi = 3 * M - 2; }
    else              { lo = M + 1; hi = 3 * M - 1; }
    m1 = m2 = 0;
    for (int p = lo; p <= hi; p++) { m1 |= 1ull << p; m2 |= 1ull << p; }
    lo1 = lo2 = lo;
    S2 = hi - lo + 1;

    int dStart = (N & 1) ? M + 1 : M;
    dcBlock = dStart + 3;
    dcSuper = dcBlock - 1;
    if (getenv("DCB")) dcBlock = atoi(getenv("DCB"));
    if (getenv("DCS")) dcSuper = atoi(getenv("DCS")); else dcSuper = dcBlock - 1;
    if (dcBlock >= N)  dcBlock = N - 1;
    if (dcSuper >= dcBlock) dcSuper = dcBlock - 1;
    if (dcSuper < dStart) dcSuper = dStart;

    unsigned hw = thread::hardware_concurrency();
    int nthreads = (argc >= 3) ? atoi(argv[2]) : (int)hw;
    if (nthreads < 1) nthreads = 1;

    vector<Task> tasks;
    bool useSym = !(getenv("SYM") && atoi(getenv("SYM")) == 0);
    if (useSym) {
        tasks = enumReps();
        printf("  symmetry: reps=%zu (G4 orbits, weight=orbit size)\n", tasks.size());
    } else if ((N & 1) == 0) {
        vector<u64> combos;
        genCombos(1, M - 1, 1ull, combos);
        for (u64 S : combos) tasks.push_back({-1, S, 2});
    } else {
        vector<u64> combos;
        for (int w = 0; w <= M; w++) {
            combos.clear();
            genCombos(0, M, 0, combos);
            int wt = (w == M) ? 1 : 2;
            for (u64 S : combos) {
                if (S & (1ull << w)) continue;
                tasks.push_back({w, S, wt});
            }
        }
    }

    auto t0 = chrono::steady_clock::now();

    atomic<size_t> next(0);
    vector<u64> threadCnt(nthreads, 0);
    atomic<u64> tChecks(0), tScan(0), tBlk(0), tBlkSkip(0), tSumL(0), tBlocks(0);
    vector<thread> pool;
    for (int t = 0; t < nthreads; t++) {
        pool.emplace_back([&, t]() {
            Ctx ctx;
            for (;;) {
                size_t i = next.fetch_add(1);
                if (i >= tasks.size()) break;
                solveTask(tasks[i], ctx);
                threadCnt[t] += ctx.cnt * (u64)tasks[i].wt;
                ctx.cnt = 0;
            }
            tChecks.fetch_add(ctx.checks); tScan.fetch_add(ctx.scan);
            tBlk.fetch_add(ctx.blk); tBlkSkip.fetch_add(ctx.blkSkip);
            tSumL.fetch_add(ctx.sumL);
            tBlocks.fetch_add((u64)ctx.zblk.size());
        });
    }
    for (auto &th : pool) th.join();
    u64 total = 0;
    for (u64 v : threadCnt) total += v;

    auto t1 = chrono::steady_clock::now();
    double sec = chrono::duration<double>(t1 - t0).count();
    u64 blk = tBlk.load();
    double skipPct = blk ? 100.0 * (double)tBlkSkip.load() / (double)blk : 0.0;
    printf("RESULT n=%d count=%llu time=%.3f threads=%d tasks=%zu checks=%llu scan=%llu sumL=%llu blkTests=%llu skip=%.1f%% blocksLast=%llu DCB=%d DCS=%d\n",
           N, (unsigned long long)total, sec, nthreads, tasks.size(),
           (unsigned long long)tChecks.load(), (unsigned long long)tScan.load(),
           (unsigned long long)tSumL.load(),
           (unsigned long long)tBlkSkip.load(), skipPct,
           (unsigned long long)tBlocks.load(), dcBlock, dcSuper);
    return 0;
}
