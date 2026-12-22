// ============================================================
// nqp_fenzhi_ztree_parallel_stats.cpp — 逐对称类统计变体
//
// = nqp_fenzhi_ztree_parallel.cpp 内核 + 每个对称类(任务)的统计:
//   1) 三段用时: 下半回溯存储 tDown / 上半回溯 tUp / 拼接 tJoin
//   2) 下半表数据: 超块数 sup / 块数 blk / 叶数 leaves / 字节数
//      (叶 24B = D1+D2+key 各 8B; 块、超块各 16B)
//   3) 上半布局数 upN(16B/布局)
//   4) 拼接: 块测试数 blkT / 块级跳过数 blkSkip(跳过率=skip/blkT)
//      叶扫描量 scan / 完整判定次数 checks(判定率=checks/scan)
//
// 每任务由单线程独占处理, 统计按下标写入 → 无锁。
// 注意: tDown/tUp/tJoin 为该线程内的墙钟时间, 多线程带宽竞争下
//       各类之和 > 总墙钟时间, 比例仅供相对比较。
//
// 输出: RESULT 行(与主程序同格式, 便于对账)
//       + 每类一行 CSV, 前缀 CLS:
//  CLS,idx,w,S,wt,cnt,leaves,sup,blk,bytesDown,upN,upBytes,tDown,tUp,tJoin,blkT,blkSkip,skip%,scan,checks,judge%
//
// 编译: clang++ -O3 -std=c++17 -o nqp_fenzhi_ztree_parallel_stats nqp_fenzhi_ztree_parallel_stats.cpp
// 运行: ./nqp_fenzhi_ztree_parallel_stats <n> [线程数]   (4<=n<=24)
//       环境变量 DCB/DCS/SYM 同主程序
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
static int gRstat = 0;
static atomic<u64> rHist[65], rLeaf[65], rCnt[65], rCom[65], rOr[65];
static int joinU = 0;   // 拼接叶循环展开: 0=原版逐叶; 4/8=先合并U个键掩码再分支(整组无冲突则整组通过)
static int oddW = 1;    // 奇皇后实验开关: 1=现行(中皇后列+对角线并入下半生成期剪枝, 冲突布局不生成);
static int dupOn = 0;       // DUP 探针: 统计任务内 (d1,d2) 对与 zkey 的重复率 + 键 trie 节点数
static int dupSamp = 16;    // DUPSAMP: 每 k 个任务抽样 1 个做探针
static u64  dupCap = 2000000;   // DUPCAP: 叶数超过此值的任务跳过探针(控内存/时间)
static u64  trieCap = 300000;   // TRIECAP: distinct 键数超过此值跳过 trie 统计(控内存)
static int tsort = 0;       // TSORT=1: 按 TFILE 里上轮实测任务耗时降序重排任务再发放
static const char *tfile = nullptr, *tdump = nullptr;
                        // 0=对照(下半生成不带中皇后对角线, 冲突布局照常生成存储, 拼接期逐叶补查w冲突)
                        // 两种模式的解数必须完全一致, 用于量化"奇皇后并入生成"的剪枝收益

struct ZBlock { u64 com; u32 beg, end; };   // 16B/块
struct ZSuper { u64 com; u32 b0, b1;  };    // 16B/超块

struct Ctx {
    vector<u64> down1, down2, zkey;      // 下半布局: 绝对 D1/D2 掩码 + 8B 重叠键
    vector<u64> up1, up2;                // 上半布局(先枚举存储)
    vector<ZBlock> zblk;
    vector<ZSuper> zsup;
    u64 checks = 0, scan = 0, blk = 0, blkSkip = 0, sumL = 0;
    u64 supRead = 0, blkRead = 0;   // 真实访存: 超块/块被实际读取的次数
    u64 cnt = 0;
    u64 jbase1 = 0, jbase2 = 0;     // ODDW=0 时: 中皇后 a1/a2 对角线索引位, 拼接期逐叶补查
    u64 wJ = 0;                     // ODDW=0 时: 拼接期被中皇后冲突剪掉的叶次数(累计)
    double tDown = 0, tUp = 0, tJoin = 0;   // 本任务三段用时(秒)
    int probeOn = 0;                // 本任务是否做 DUP 探针(worker 按抽样决定)
    u64 dupT = 0, dupD = 0, dupK = 0, trieN = 0;   // 探针: 采样叶总数 / (d1,d2) distinct / zkey distinct / trie 节点
    vector<u32> trieBuf;            // 探针 trie 工作区(线程私有, 禁止 static: 多线程并发会崩)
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
// 单叶完整判定: ODDW=0 时先补查中皇后对角线冲突(jb1/jb2 非零), 再做上下半完整判定
static inline int leafPass(Ctx &ctx, u64 jb1, u64 jb2, u64 a1, u64 a2, u64 d1, u64 d2)
{
    if (jb1 && ((d1 & jb1) | (d2 & jb2))) { ++ctx.wJ; return 0; }
    return ((a1 & d1) | (a2 & d2)) == 0;
}

static inline u64 joinOne(Ctx &ctx, u64 a1, u64 a2)
{
    u64 auKey = rawKey(a1, a2);
    const u64 jb1 = ctx.jbase1, jb2 = ctx.jbase2;
    u64 local = 0;
    const ZSuper *zs = ctx.zsup.data();
    const ZBlock *zb = ctx.zblk.data();
    const u64 *zk = ctx.zkey.data();
    const u64 *D1 = ctx.down1.data(), *D2 = ctx.down2.data();
    for (size_t sp = 0; sp < ctx.zsup.size(); sp++) {
        ++ctx.supRead;
        if (zs[sp].com & auKey) {
            ctx.blk += zs[sp].b1 - zs[sp].b0;
            ctx.blkSkip += zs[sp].b1 - zs[sp].b0;
            continue;
        }
        for (u32 b = zs[sp].b0; b < zs[sp].b1; b++) {
            ++ctx.blk; ++ctx.blkRead;
            if (zb[b].com & auKey) { ++ctx.blkSkip; continue; }
            const u32 e0 = zb[b].end;
            u32 t = zb[b].beg;
            if (joinU == 4) {
                for (; t + 4 <= e0; t += 4) {
                    ctx.scan += 4;
                    u64 kor = zk[t] | zk[t+1] | zk[t+2] | zk[t+3];
                    if (!(kor & auKey)) {
                        ctx.checks += 4;
                        local += leafPass(ctx, jb1, jb2, a1, a2, D1[t  ], D2[t  ]);
                        local += leafPass(ctx, jb1, jb2, a1, a2, D1[t+1], D2[t+1]);
                        local += leafPass(ctx, jb1, jb2, a1, a2, D1[t+2], D2[t+2]);
                        local += leafPass(ctx, jb1, jb2, a1, a2, D1[t+3], D2[t+3]);
                    } else {
                        if (!(zk[t  ] & auKey)) { ++ctx.checks; local += leafPass(ctx, jb1, jb2, a1, a2, D1[t  ], D2[t  ]); }
                        if (!(zk[t+1] & auKey)) { ++ctx.checks; local += leafPass(ctx, jb1, jb2, a1, a2, D1[t+1], D2[t+1]); }
                        if (!(zk[t+2] & auKey)) { ++ctx.checks; local += leafPass(ctx, jb1, jb2, a1, a2, D1[t+2], D2[t+2]); }
                        if (!(zk[t+3] & auKey)) { ++ctx.checks; local += leafPass(ctx, jb1, jb2, a1, a2, D1[t+3], D2[t+3]); }
                    }
                }
            } else if (joinU == 8) {
                for (; t + 8 <= e0; t += 8) {
                    ctx.scan += 8;
                    u64 kor = zk[t] | zk[t+1] | zk[t+2] | zk[t+3]
                            | zk[t+4] | zk[t+5] | zk[t+6] | zk[t+7];
                    if (!(kor & auKey)) {
                        ctx.checks += 8;
                        for (int j = 0; j < 8; j++)
                            local += leafPass(ctx, jb1, jb2, a1, a2, D1[t+j], D2[t+j]);
                    } else {
                        for (int j = 0; j < 8; j++) {
                            if (!(zk[t+j] & auKey)) {
                                ++ctx.checks;
                                local += leafPass(ctx, jb1, jb2, a1, a2, D1[t+j], D2[t+j]);
                            }
                        }
                    }
                }
            }
            for (; t < e0; t++) {
                ++ctx.scan;
                if (zk[t] & auKey) continue;
                ++ctx.checks;
                local += leafPass(ctx, jb1, jb2, a1, a2, D1[t], D2[t]);
            }
        }
    }
    return local;
}

// ---------- DUP 探针: 任务内重复布局统计 ----------
// 完整判定 leafPass 只依赖叶的 (d1,d2) 对角线掩码对, 折叠单位是 (d1,d2) 二元组
// (键 zk 不完备, 键相同但 d1/d2 分裂不同则完整判定行为可不同), 同时统计键级重复与键 trie 节点数
static void dupProbe(Ctx &ctx)
{
    size_t L = ctx.down1.size();
    if (L < 2 || L > dupCap) return;
    // (d1,d2) 对重复率
    vector<pair<u64, u64>> v(L);
    for (size_t i = 0; i < L; i++) v[i] = { ctx.down1[i], ctx.down2[i] };
    sort(v.begin(), v.end());
    u64 d12 = 1;
    for (size_t i = 1; i < L; i++) if (v[i] != v[i - 1]) d12++;
    // 键级重复率
    vector<u64> k(ctx.zkey);
    sort(k.begin(), k.end());
    u64 dk = 1;
    for (size_t i = 1; i < k.size(); i++) if (k[i] != k[i - 1]) dk++;
    // 键 trie 节点数: 对 distinct 键按位建二叉 trie(位宽 = 键宽 4M-2)
    // 仅对 distinct 键数不超过 trieCap 的任务建(控内存: 节点数 ≤ trieCap × 键宽 × 8B/线程)
    const int kw = 4 * M - 2;
    if (dk <= trieCap) {
        vector<u32> &trie = ctx.trieBuf;    // 线程私有工作区(static 会多线程竞争崩溃)
        trie.clear(); trie.push_back(0); trie.push_back(0);   // 根 = 节点 0
        u64 prev = ~0ull;
        for (u64 key : k) {
            if (key == prev) continue;      // 跳过重复, 只插 distinct
            prev = key;
            u32 cur = 0;
            for (int b = kw - 1; b >= 0; b--) {
                int bit = (int)((key >> b) & 1);
                u32 nxt = trie[2 * (size_t)cur + bit];
                if (nxt == 0) {
                    trie.push_back(0); trie.push_back(0);
                    nxt = (u32)(trie.size() / 2 - 1);
                    trie[2 * (size_t)cur + bit] = nxt;
                }
                cur = nxt;
            }
        }
        ctx.trieN += (u64)trie.size() / 2 - 1;
    }
    ctx.dupT += (u64)L;
    ctx.dupD += d12;
    ctx.dupK += dk;
}

// ---------- 偶皇后: 上半列集 S(必含列0), 下半列集为其补集 ----------
static void solveEven(Ctx &ctx, u64 Smask)
{
    int Lmask = (int)(FULLMASK ^ Smask);
    ctx.jbase1 = 0; ctx.jbase2 = 0;          // 偶皇后无中皇后, 拼接期补查关闭
    ctx.down1.clear(); ctx.down2.clear(); ctx.zkey.clear();
    ctx.zblk.clear(); ctx.zsup.clear();
    auto a = chrono::steady_clock::now();
    dfsDown(ctx, M, 0, 0, 0, Lmask, 0, 0);
    auto b = chrono::steady_clock::now();
    ctx.tDown = chrono::duration<double>(b - a).count();
    ctx.sumL += ctx.down1.size();
    if (ctx.probeOn) dupProbe(ctx);
    ctx.up1.clear(); ctx.up2.clear();
    collectUp(ctx, 0, M, 0, 0, 0, (int)Smask, 0, 0, 0, 0);
    auto c = chrono::steady_clock::now();
    ctx.tUp = chrono::duration<double>(c - b).count();
    u64 cnt = 0;
    for (size_t i = 0; i < ctx.up1.size(); i++)
        cnt += joinOne(ctx, ctx.up1[i], ctx.up2[i]);
    auto d = chrono::steady_clock::now();
    ctx.tJoin = chrono::duration<double>(d - c).count();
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
    ctx.jbase1 = 0; ctx.jbase2 = 0;   // wJ 跨任务累计, 不清零(与 checks 同口径)
    // ODDW=1: 中间皇后的列与对角线并入初始剪枝, 冲突布局根本不生成(现行实现)
    // ODDW=0: 下半按列集 Lmask 照常生成(可能含与中皇后共对角线的布局, 表更大),
    //         冲突判定推迟到拼接期逐叶补查(jbase), 用于对照量化生成期剪枝的收益
    auto a = chrono::steady_clock::now();
    if (oddW)
        dfsDown(ctx, M + 1, (1 << w), (1 << w) << 1, (1 << w) >> 1, Lmask, 0, 0);
    else {
        ctx.jbase1 = base1; ctx.jbase2 = base2;
        dfsDown(ctx, M + 1, 0, 0, 0, Lmask, 0, 0);
    }
    auto b = chrono::steady_clock::now();
    ctx.tDown = chrono::duration<double>(b - a).count();
    ctx.sumL += ctx.down1.size();
    if (ctx.probeOn) dupProbe(ctx);
    ctx.up1.clear(); ctx.up2.clear();
    collectUp(ctx, 0, M, 0, 0, 0, (int)Smask, 0, 0, base1, base2);
    auto c = chrono::steady_clock::now();
    ctx.tUp = chrono::duration<double>(c - b).count();
    u64 cnt = 0;
    for (size_t i = 0; i < ctx.up1.size(); i++)
        cnt += joinOne(ctx, ctx.up1[i], ctx.up2[i]);
    auto d = chrono::steady_clock::now();
    ctx.tJoin = chrono::duration<double>(d - c).count();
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

// ---------- 逐类统计 ----------
struct TStat {
    int w; u64 Smask; int wt;
    u64 cnt;                       // 本类原始解数(未乘权重)
    u64 leaves, sup, blk;          // 下半表: 叶/超块/块
    u64 bytesDown;                 // 下半表字节数 = 叶*24 + 块*16 + 超块*16
    u64 upN, upBytes;              // 上半布局数, 16B/布局
    u64 blkT, blkSkip;             // 块测试数 / 块级跳过数
    u64 scan, checks;              // 叶扫描量 / 完整判定次数
    double tDown, tUp, tJoin;      // 三段用时(秒)
};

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
    if (getenv("RSTAT")) gRstat = atoi(getenv("RSTAT"));
    if (getenv("JOINU")) joinU = atoi(getenv("JOINU"));   // 0/4/8
    if (getenv("ODDW")) oddW = atoi(getenv("ODDW"));      // 0/1 奇皇后剪枝位置对照
    if (getenv("DUP")) dupOn = atoi(getenv("DUP"));       // 1=启用重复布局探针
    if (getenv("DUPSAMP")) dupSamp = atoi(getenv("DUPSAMP"));
    if (getenv("DUPCAP")) dupCap = strtoull(getenv("DUPCAP"), nullptr, 10);
    if (getenv("TRIECAP")) trieCap = strtoull(getenv("TRIECAP"), nullptr, 10);
    if (getenv("TSORT")) tsort = atoi(getenv("TSORT"));   // 1=按上轮实测耗时降序发任务
    if (getenv("TFILE")) tfile = getenv("TFILE");         // 上轮 TDUMP 输出的任务耗时文件
    if (getenv("TDUMP")) tdump = getenv("TDUMP");         // 本轮运行后 dump 每任务耗时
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

    // TSORT: 按上一轮实测的任务耗时降序重排, 大任务先跑, 消尾部拖尾(负载均衡实验)
    if (tsort && tfile) {
        vector<double> cost(tasks.size(), 0);
        FILE *f = fopen(tfile, "r");
        if (!f) { printf("TSORT ERROR: cannot open %s\n", tfile); return 1; }
        char line[256];
        int nread = 0;
        while (fgets(line, sizeof line, f)) {
            if (strncmp(line, "TSK,", 4) == 0) {
                int idx; double c;
                if (sscanf(line + 4, "%d,%lf", &idx, &c) == 2 && idx >= 0 && idx < (int)cost.size()) {
                    cost[idx] = c; nread++;
                }
            }
        }
        fclose(f);
        vector<size_t> ord(tasks.size());
        for (size_t i = 0; i < ord.size(); i++) ord[i] = i;
        sort(ord.begin(), ord.end(), [&](size_t x, size_t y) { return cost[x] > cost[y]; });
        vector<Task> nt;
        nt.reserve(tasks.size());
        for (size_t i : ord) nt.push_back(tasks[i]);
        tasks.swap(nt);
        printf("TSORT: %d task costs read from %s, tasks reordered desc\n", nread, tfile);
    }

    auto t0 = chrono::steady_clock::now();

    vector<TStat> stats(tasks.size());
    atomic<size_t> next(0);
    vector<u64> threadCnt(nthreads, 0);
    atomic<u64> tChecks(0), tScan(0), tBlk(0), tBlkSkip(0), tSumL(0), tBlocks(0), tSup(0), tSupRead(0), tBlkRead(0), tWJ(0);
    atomic<u64> gDupT(0), gDupD(0), gDupK(0), gTrieN(0);
    vector<thread> pool;
    for (int t = 0; t < nthreads; t++) {
        pool.emplace_back([&, t]() {
            Ctx ctx;
            for (;;) {
                size_t i = next.fetch_add(1);
                if (i >= tasks.size()) break;
                Task &tk = tasks[i];
                ctx.probeOn = dupOn && (i % (size_t)dupSamp == 0);
                u64 c0 = ctx.checks, s0 = ctx.scan, b0 = ctx.blk, bs0 = ctx.blkSkip;
                solveTask(tk, ctx);
                TStat &st = stats[i];
                st.w = tk.w; st.Smask = tk.Smask; st.wt = tk.wt;
                st.cnt = ctx.cnt;
                st.leaves = ctx.down1.size();
                st.sup = ctx.zsup.size();
                st.blk = ctx.zblk.size();
                st.bytesDown = st.leaves * 24 + st.blk * 16 + st.sup * 16;
                st.upN = ctx.up1.size();
                st.upBytes = st.upN * 16;
                st.blkT = ctx.blk - b0;
                st.blkSkip = ctx.blkSkip - bs0;
                st.scan = ctx.scan - s0;
                st.checks = ctx.checks - c0;
                st.tDown = ctx.tDown; st.tUp = ctx.tUp; st.tJoin = ctx.tJoin;
                if (gRstat) {
                    for (size_t b = 0; b < ctx.zblk.size(); ++b) {
                        u64 o = 0;
                        u32 e = ctx.zblk[b].end;
                        for (u32 q = ctx.zblk[b].beg; q < e; ++q) o |= ctx.zkey[q];
                        int r = __builtin_popcountll(o & ~ctx.zblk[b].com);
                        if (r > 64) r = 64;
                        rHist[r]++; rLeaf[r] += (e - ctx.zblk[b].beg);
                        rCnt[r]++;
                        rCom[r] += __builtin_popcountll(ctx.zblk[b].com);
                        rOr[r] += __builtin_popcountll(o);
                    }
                }
                threadCnt[t] += ctx.cnt * (u64)tk.wt;
                ctx.cnt = 0;
            }
            tChecks.fetch_add(ctx.checks); tScan.fetch_add(ctx.scan);
            tBlk.fetch_add(ctx.blk); tBlkSkip.fetch_add(ctx.blkSkip);
            tSumL.fetch_add(ctx.sumL);
            tWJ.fetch_add(ctx.wJ);
            tBlocks.fetch_add((u64)ctx.zblk.size());
            tSup.fetch_add((u64)ctx.zsup.size());
            tSupRead.fetch_add(ctx.supRead); tBlkRead.fetch_add(ctx.blkRead);
            gDupT.fetch_add(ctx.dupT); gDupD.fetch_add(ctx.dupD);
            gDupK.fetch_add(ctx.dupK); gTrieN.fetch_add(ctx.trieN);
        });
    }
    for (auto &th : pool) th.join();
    u64 total = 0;
    for (u64 v : threadCnt) total += v;

    auto t1 = chrono::steady_clock::now();
    double sec = chrono::duration<double>(t1 - t0).count();
    u64 blk = tBlk.load();
    double skipPct = blk ? 100.0 * (double)tBlkSkip.load() / (double)blk : 0.0;
    if (gRstat) {
        printf("RSTAT n=%d  r  blocks  leaves  avgLeafPerBlk  avgCom  avgOr\n", N);
        u64 totB = 0, totL = 0;
        for (int r = 0; r <= 64; ++r) { totB += rHist[r].load(); totL += rLeaf[r].load(); }
        for (int r = 0; r <= 64; ++r) {
            u64 b = rHist[r].load(); if (!b) continue;
            printf("RSTAT r=%d blocks=%llu pct=%.2f%% leaves=%llu avgLeaf=%.1f com=%.2f or=%.2f\n",
                   r, (unsigned long long)b, 100.0*b/totB,
                   (unsigned long long)rLeaf[r].load(),
                   rLeaf[r].load()/(double)b, rCom[r].load()/(double)rCnt[r].load(),
                   rOr[r].load()/(double)rCnt[r].load());
        }
        printf("RSTAT TOTAL blocks=%llu leaves=%llu avgLeaf=%.1f\n",
               (unsigned long long)totB, (unsigned long long)totL, totB? totL/(double)totB:0);
    }
    printf("RESULT n=%d count=%llu time=%.3f threads=%d tasks=%zu checks=%llu scan=%llu sumL=%llu blkTests=%llu skip=%.1f%% blocksLast=%llu supLast=%llu supRead=%llu blkRead=%llu DCB=%d DCS=%d JOINU=%d ODDW=%d wJ=%llu\n",
           N, (unsigned long long)total, sec, nthreads, tasks.size(),
           (unsigned long long)tChecks.load(), (unsigned long long)tScan.load(),
           (unsigned long long)tSumL.load(),
           (unsigned long long)tBlkSkip.load(), skipPct,
           (unsigned long long)tBlocks.load(), (unsigned long long)tSup.load(),
           (unsigned long long)tSupRead.load(), (unsigned long long)tBlkRead.load(),
           dcBlock, dcSuper, joinU, oddW, (unsigned long long)tWJ.load());

    // TSORT 配套: dump 每任务实测耗时(三段之和), 供下一轮 TSORT=1 排序
    if (tdump) {
        FILE *f = fopen(tdump, "w");
        if (f) {
            for (size_t i = 0; i < stats.size(); i++)
                fprintf(f, "TSK,%zu,%.6f\n", i,
                        stats[i].tDown + stats[i].tUp + stats[i].tJoin);
            fclose(f);
            printf("TDUMP: %zu task costs written to %s\n", stats.size(), tdump);
        }
    }
    // DUP 探针结果: 采样任务的叶总数 / (d1,d2) distinct / zkey distinct / 键 trie 节点
    if (dupOn) {
        u64 dT = gDupT.load(), dD = gDupD.load(), dK = gDupK.load(), tN = gTrieN.load();
        printf("DUP n=%d samp=%d leaves=%llu d12=%llu (%.2f%% of L) dkey=%llu (%.2f%% of L) trieNodes=%llu trie/L=%.3f\n",
               N, dupSamp, (unsigned long long)dT, (unsigned long long)dD,
               dT ? 100.0 * dD / dT : 0.0, (unsigned long long)dK,
               dT ? 100.0 * dK / dT : 0.0, (unsigned long long)tN,
               dT ? (double)tN / (double)dT : 0.0);
    }

    // ---- 逐类 CSV ----
    printf("CLS,idx,w,S,wt,cnt,leaves,sup,blk,bytesDown,upN,upBytes,tDown,tUp,tJoin,blkT,blkSkip,skip%%,scan,checks,judge%%\n");
    for (size_t i = 0; i < stats.size(); i++) {
        const TStat &st = stats[i];
        double sk = st.blkT ? 100.0 * (double)st.blkSkip / (double)st.blkT : 0.0;
        double jd = st.scan ? 100.0 * (double)st.checks / (double)st.scan : 0.0;
        printf("CLS,%zu,%d,%llx,%d,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%.6f,%.6f,%.6f,%llu,%llu,%.2f,%llu,%llu,%.3f\n",
               i, st.w, (unsigned long long)st.Smask, st.wt,
               (unsigned long long)st.cnt,
               (unsigned long long)st.leaves,
               (unsigned long long)st.sup,
               (unsigned long long)st.blk,
               (unsigned long long)st.bytesDown,
               (unsigned long long)st.upN,
               (unsigned long long)st.upBytes,
               st.tDown, st.tUp, st.tJoin,
               (unsigned long long)st.blkT,
               (unsigned long long)st.blkSkip, sk,
               (unsigned long long)st.scan,
               (unsigned long long)st.checks, jd);
    }
    // 汇总: 三段用时之和与总字节数
    double sD = 0, sU = 0, sJ = 0; u64 bDown = 0, bUp = 0;
    for (const TStat &st : stats) {
        sD += st.tDown; sU += st.tUp; sJ += st.tJoin;
        bDown += st.bytesDown; bUp += st.upBytes;
    }
    printf("SUM tDown=%.3f tUp=%.3f tJoin=%.3f bytesDownAll=%.3fMB upBytesAll=%.3fMB (三段之和为线程内墙钟, 多线程下>总墙钟)\n",
           sD, sU, sJ, bDown / 1e6, bUp / 1e6);
    return 0;
}
