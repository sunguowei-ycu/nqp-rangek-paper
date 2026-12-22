// ============================================================
// nqp_group.cpp — 块内"数据驱动位分裂"实验版（块 -> 微块 -> 叶）
//   GROUP=t: 建表后把每个块按 t 个最优位（q_b*p_b 最大）分成 2^t 个
//   连续微块，每个微块带自己的 com'。拼接时先查块 com，再逐个微块
//   查 com'，命中的微块才扫叶。命中集合与逐叶判定完全等价（不丢解）。
//   微块内叶仍连续存储，顺序按投影值重排（计数排序）。
// 编译: clang++ -O3 -std=c++17 -o nqp_group nqp_group.cpp
// ============================================================
// 原统计变体说明:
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
static int joinU = 0;
static int reback = 0;   // 1=纯回溯对照: 不建表, 对每个上半布局直接做带冲突剪枝的下半 DFS
static int groupT = 0;   // 0=不分组; t=块内按 t 个最优位分 2^t 个微块
static int groupMin = 32; // 只对叶数 >= groupMin 的块分组(小块分组是负优化)   // 拼接叶循环展开: 0=原版逐叶; 4/8=先合并U个键掩码再分支(整组无冲突则整组通过)

struct ZBlock { u64 com; u32 beg, end, g0, g1; };  // 块: 叶范围 + 微块范围
struct ZGrp   { u64 com; u32 beg, end; };          // 微块: 16B
struct ZSuper { u64 com; u32 b0, b1;  };    // 16B/超块

struct Ctx {
    vector<u64> down1, down2, zkey;      // 下半布局: 绝对 D1/D2 掩码 + 8B 重叠键
    vector<u64> up1, up2;                // 上半布局(先枚举存储)
    vector<ZBlock> zblk;
    vector<ZGrp> zgrp;
    u64 grpProbe = 0, grpSkip = 0;
    vector<ZSuper> zsup;
    u64 checks = 0, scan = 0, blk = 0, blkSkip = 0, sumL = 0;
    u64 supRead = 0, blkRead = 0;   // 真实访存: 超块/块被实际读取的次数
    u64 cnt = 0;
    double tDown = 0, tUp = 0, tJoin = 0;   // 本任务三段用时(秒)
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


// ---------- 块内数据驱动位分裂: 块 -> 2^t 个连续微块 ----------
// 选位: 对每块, 取 q_b*p_b 最大的 t 个非 com 位
//   q_b = 上半布局键中该位为 1 的比例; p_b = 块内叶中该位为 1 的比例
static void regroup(Ctx &ctx)
{
    int t = groupT;
    if (t <= 0 || t > 6) return;
    int W = 2 * S2;
    std::vector<double> q(W, 0.0);
    size_t U = ctx.up1.size();
    for (size_t i = 0; i < U; i++) {
        u64 k = rawKey(ctx.up1[i], ctx.up2[i]);
        for (int b = 0; b < W; b++) if ((k >> b) & 1) q[b] += 1.0;
    }
    if (U) for (int b = 0; b < W; b++) q[b] /= (double)U;

    std::vector<u64> nk; nk.reserve(ctx.zkey.size());
    std::vector<u64> nd1, nd2;
    nd1.reserve(ctx.down1.size()); nd2.reserve(ctx.down2.size());
    std::vector<ZGrp> ng; ng.reserve(ctx.zblk.size() * (size_t)(1 << t));

    std::vector<std::pair<double,int>> cand;
    std::vector<u32> off;
    for (size_t bi = 0; bi < ctx.zblk.size(); bi++) {
        u32 b0 = ctx.zblk[bi].beg, b1 = ctx.zblk[bi].end;
        u32 n = b1 - b0;
        int bits[6]; int nb = 0;
        if (n > 0) {
            cand.clear();
            int probe = (int)std::min((u32)24, n);   // 抽样估计 p_b(全量遍历 42 位太贵)
            for (int b = 0; b < W; b++) {
                if ((ctx.zblk[bi].com >> b) & 1) continue;
                int ones = 0;
                for (u32 i = b0; i < b0 + (u32)probe; i++) if ((ctx.zkey[i] >> b) & 1) ones++;
                if (ones == 0 || ones == probe) continue;
                double g = q[b] * (double)ones / (double)probe;
                if (g > 0.0) cand.push_back({ g, b });
            }
            std::sort(cand.begin(), cand.end(),
                      [](const std::pair<double,int>&x, const std::pair<double,int>&y){
                          return x.first > y.first; });
            nb = (int)std::min((size_t)t, cand.size());
            for (int i = 0; i < nb; i++) bits[i] = cand[i].second;
        }
        if (n < (u32)groupMin) {           // 小块的每次探测成本 ~ 一次叶扫描, 分组纯亏
            u32 base0 = (u32)nk.size();    // 但仍需按原序搬到新数组
            nk.resize(nk.size() + n);
            nd1.resize(nd1.size() + n); nd2.resize(nd2.size() + n);
            for (u32 i = b0; i < b1; i++) {
                nk[base0 + (i - b0)] = ctx.zkey[i];
                nd1[base0 + (i - b0)] = ctx.down1[i];
                nd2[base0 + (i - b0)] = ctx.down2[i];
            }
            ctx.zblk[bi].beg = base0; ctx.zblk[bi].end = base0 + n;
            ctx.zblk[bi].g0 = ctx.zblk[bi].g1 = 0;
            continue;
        }
        int G = 1 << nb;
        off.assign(G + 1, 0);
        for (u32 i = b0; i < b1; i++) {
            int tag = 0;
            for (int j = 0; j < nb; j++) if ((ctx.zkey[i] >> bits[j]) & 1) tag |= 1 << j;
            off[tag + 1]++;
        }
        for (int g = 0; g < G; g++) off[g + 1] += off[g];

        u32 base = (u32)nk.size();
        nk.resize(nk.size() + n);
        nd1.resize(nd1.size() + n); nd2.resize(nd2.size() + n);
        std::vector<u32> pos(off.begin(), off.end() - 1);
        for (u32 i = b0; i < b1; i++) {
            int tag = 0;
            for (int j = 0; j < nb; j++) if ((ctx.zkey[i] >> bits[j]) & 1) tag |= 1 << j;
            u32 dst = base + pos[tag]++;
            nk[dst] = ctx.zkey[i]; nd1[dst] = ctx.down1[i]; nd2[dst] = ctx.down2[i];
        }
        u32 g0 = (u32)ng.size();
        for (int g = 0; g < G; g++) {
            u32 sb = base + off[g], se = base + off[g + 1];
            u64 c = ~0ull;
            for (u32 i = sb; i < se; i++) c &= nk[i];
            if (sb == se) c = 0;
            ng.push_back({ c, sb, se });
        }
        ctx.zblk[bi].beg = base; ctx.zblk[bi].end = base + n;
        ctx.zblk[bi].g0 = g0;    ctx.zblk[bi].g1 = (u32)ng.size();
    }
    ctx.zkey.swap(nk); ctx.down1.swap(nd1); ctx.down2.swap(nd2); ctx.zgrp.swap(ng);
}

// ---------- 纯回溯对照: 对单个上半布局直接做带冲突剪枝的下半 DFS ----------
// 剪枝 = (a1&au1)|(a2&au2) != 0 (全 64 位对角线掩码, 与拼接完整判定同语义,
// 但在中间层剪掉整棵子树)。列冲突不可能(上下半列集互补), 行不重叠。
// 末行(N-1)内联判定, 不再递归(借鉴 Yao 2025 末行优化)。
static u64 dfsBack(int row, int colMask, int ld, int rd, int allowed,
                   u64 a1, u64 a2, u64 au1, u64 au2, u64 local, u64 &nodes)
{
    int avail = allowed & ~(colMask | ld | rd);
    if (row == N - 1) {                       // 末行: 直接判定
        while (avail) {
            int bit = avail & (-avail); avail ^= bit;
            int c = __builtin_ctz(bit);
            ++nodes;
            u64 n1 = a1 | (1ull << (row - c + N - 1));
            u64 n2 = a2 | (1ull << (row + c));
            if (!((n1 & au1) | (n2 & au2))) ++local;
        }
        return local;
    }
    while (avail) {
        int bit = avail & (-avail); avail ^= bit;
        int c = __builtin_ctz(bit);
        ++nodes;
        u64 n1 = a1 | (1ull << (row - c + N - 1));
        u64 n2 = a2 | (1ull << (row + c));
        if ((n1 & au1) | (n2 & au2)) continue;   // 与上半对角线冲突: 剪整棵子树
        local = dfsBack(row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1,
                        allowed, n1, n2, au1, au2, local, nodes);
    }
    return local;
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
    if (groupT > 0) {
        const ZGrp *zg = ctx.zgrp.data();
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
                if (zb[b].g1 == zb[b].g0) {            // 未分组的块: 直接扫叶
                    for (u32 t = zb[b].beg; t < zb[b].end; t++) {
                        ++ctx.scan;
                        if (zk[t] & auKey) continue;
                        ++ctx.checks;
                        local += (((a1 & D1[t]) | (a2 & D2[t])) == 0);
                    }
                    continue;
                }
                for (u32 g = zb[b].g0; g < zb[b].g1; g++) {
                    ++ctx.grpProbe;
                    if (zg[g].com & auKey) { ++ctx.grpSkip; continue; }
                    for (u32 t = zg[g].beg; t < zg[g].end; t++) {
                        ++ctx.scan;
                        if (zk[t] & auKey) continue;
                        ++ctx.checks;
                        local += (((a1 & D1[t]) | (a2 & D2[t])) == 0);
                    }
                }
            }
        }
        return local;
    }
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
                        local += (((a1 & D1[t  ]) | (a2 & D2[t  ])) == 0);
                        local += (((a1 & D1[t+1]) | (a2 & D2[t+1])) == 0);
                        local += (((a1 & D1[t+2]) | (a2 & D2[t+2])) == 0);
                        local += (((a1 & D1[t+3]) | (a2 & D2[t+3])) == 0);
                    } else {
                        if (!(zk[t  ] & auKey)) { ++ctx.checks; local += (((a1 & D1[t  ]) | (a2 & D2[t  ])) == 0); }
                        if (!(zk[t+1] & auKey)) { ++ctx.checks; local += (((a1 & D1[t+1]) | (a2 & D2[t+1])) == 0); }
                        if (!(zk[t+2] & auKey)) { ++ctx.checks; local += (((a1 & D1[t+2]) | (a2 & D2[t+2])) == 0); }
                        if (!(zk[t+3] & auKey)) { ++ctx.checks; local += (((a1 & D1[t+3]) | (a2 & D2[t+3])) == 0); }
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
                            local += (((a1 & D1[t+j]) | (a2 & D2[t+j])) == 0);
                    } else {
                        for (int j = 0; j < 8; j++) {
                            if (!(zk[t+j] & auKey)) {
                                ++ctx.checks;
                                local += (((a1 & D1[t+j]) | (a2 & D2[t+j])) == 0);
                            }
                        }
                    }
                }
            }
            for (; t < e0; t++) {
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
    if (reback) {
        ctx.up1.clear(); ctx.up2.clear();
        auto a = chrono::steady_clock::now();
        collectUp(ctx, 0, M, 0, 0, 0, (int)Smask, 0, 0, 0, 0);
        auto b = chrono::steady_clock::now();
        ctx.tUp = chrono::duration<double>(b - a).count();
        u64 cnt = 0;
        for (size_t i = 0; i < ctx.up1.size(); i++)
            cnt += dfsBack(M, 0, 0, 0, Lmask, 0, 0, ctx.up1[i], ctx.up2[i], 0, ctx.scan);
        ctx.tJoin = chrono::duration<double>(chrono::steady_clock::now() - b).count();
        ctx.tDown = 0;
        ctx.cnt = cnt;
        return;
    }
    ctx.down1.clear(); ctx.down2.clear(); ctx.zkey.clear();
    ctx.zblk.clear(); ctx.zsup.clear(); ctx.zgrp.clear();
    auto a = chrono::steady_clock::now();
    dfsDown(ctx, M, 0, 0, 0, Lmask, 0, 0);
    auto b = chrono::steady_clock::now();
    ctx.tDown = chrono::duration<double>(b - a).count();
    ctx.sumL += ctx.down1.size();
    ctx.up1.clear(); ctx.up2.clear();
    collectUp(ctx, 0, M, 0, 0, 0, (int)Smask, 0, 0, 0, 0);
    auto c = chrono::steady_clock::now();
    ctx.tUp = chrono::duration<double>(c - b).count();
    if (groupT > 0) regroup(ctx);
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
    if (reback) {
        ctx.up1.clear(); ctx.up2.clear();
        auto a = chrono::steady_clock::now();
        collectUp(ctx, 0, M, 0, 0, 0, (int)Smask, 0, 0, base1, base2);
        auto b = chrono::steady_clock::now();
        ctx.tUp = chrono::duration<double>(b - a).count();
        u64 cnt = 0;
        for (size_t i = 0; i < ctx.up1.size(); i++)
            cnt += dfsBack(M + 1, (1 << w), (1 << w) << 1, (1 << w) >> 1, Lmask,
                           0, 0, ctx.up1[i], ctx.up2[i], 0, ctx.scan);
        ctx.tJoin = chrono::duration<double>(chrono::steady_clock::now() - b).count();
        ctx.tDown = 0;
        ctx.cnt = cnt;
        return;
    }
    ctx.down1.clear(); ctx.down2.clear(); ctx.zkey.clear();
    ctx.zblk.clear(); ctx.zsup.clear(); ctx.zgrp.clear();
    // 中间皇后的列与对角线并入初始剪枝: 冲突布局根本不生成
    auto a = chrono::steady_clock::now();
    dfsDown(ctx, M + 1, (1 << w), (1 << w) << 1, (1 << w) >> 1, Lmask, 0, 0);
    auto b = chrono::steady_clock::now();
    ctx.tDown = chrono::duration<double>(b - a).count();
    ctx.sumL += ctx.down1.size();
    ctx.up1.clear(); ctx.up2.clear();
    collectUp(ctx, 0, M, 0, 0, 0, (int)Smask, 0, 0, base1, base2);
    auto c = chrono::steady_clock::now();
    ctx.tUp = chrono::duration<double>(c - b).count();
    if (groupT > 0) regroup(ctx);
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
    if (getenv("REBACK")) reback = atoi(getenv("REBACK")); // 1=纯回溯对照
    if (getenv("GROUP")) groupT = atoi(getenv("GROUP"));  // 0..6
    if (getenv("GMIN")) groupMin = atoi(getenv("GMIN"));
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

    vector<TStat> stats(tasks.size());
    atomic<size_t> next(0);
    vector<u64> threadCnt(nthreads, 0);
    atomic<u64> tChecks(0), tScan(0), tBlk(0), tBlkSkip(0), tSumL(0), tBlocks(0), tSup(0), tSupRead(0), tBlkRead(0);
    atomic<u64> tGrpProbe(0), tGrpSkip(0);
    vector<thread> pool;
    for (int t = 0; t < nthreads; t++) {
        pool.emplace_back([&, t]() {
            Ctx ctx;
            for (;;) {
                size_t i = next.fetch_add(1);
                if (i >= tasks.size()) break;
                Task &tk = tasks[i];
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
            tBlocks.fetch_add((u64)ctx.zblk.size());
            tSup.fetch_add((u64)ctx.zsup.size());
            tSupRead.fetch_add(ctx.supRead); tBlkRead.fetch_add(ctx.blkRead);
            tGrpProbe.fetch_add(ctx.grpProbe); tGrpSkip.fetch_add(ctx.grpSkip);
            ctx.grpProbe = ctx.grpSkip = 0;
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
    printf("RESULT n=%d count=%llu time=%.3f threads=%d tasks=%zu checks=%llu scan=%llu sumL=%llu blkTests=%llu skip=%.1f%% blocksLast=%llu supLast=%llu supRead=%llu blkRead=%llu grpProbe=%llu grpSkip=%llu DCB=%d DCS=%d JOINU=%d REBACK=%d\n",
           N, (unsigned long long)total, sec, nthreads, tasks.size(),
           (unsigned long long)tChecks.load(), (unsigned long long)tScan.load(),
           (unsigned long long)tSumL.load(),
           (unsigned long long)tBlkSkip.load(), skipPct,
           (unsigned long long)tBlocks.load(), (unsigned long long)tSup.load(),
           (unsigned long long)tSupRead.load(), (unsigned long long)tBlkRead.load(),
           (unsigned long long)tGrpProbe.load(), (unsigned long long)tGrpSkip.load(),
           dcBlock, dcSuper, joinU, reback);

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
