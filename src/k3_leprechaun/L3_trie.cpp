// ============================================================
// L3_trie.cpp —— range-3 leprechaun：trie 节点挂窗口计数 实验版
//
// 从 L3.cpp 派生，试验远期方案："按对角键组织的 trie 每个节点上挂窗口键
// 分类计数"，让被 k>=2 禁用的 trie 重新能表达窗口约束。详见
// 01_论文/框架设计/三点提醒评估与双数组方案分析.md 3.5/3.6 节。
//
// 【两跳如何映射到 trie】
//   线性版 joinOne：对每查询线性扫 ~588 个超块，
//     第一跳 S.com & auKey（对角，挡 93%）；
//     第二跳 U[i] & S.s[2-i]（窗口，挡 6%）。
//   trie 版：把超块按其 com 的 KEYBITS 位插入 trie。查询给定 auKey：
//     · 对角剪枝：auKey 第 b 位=1 ⇒ 只走 com 第 b 位=0 的分支，
//       从而不访问 93% 对角冲突超块（这正是 trie 擅长的"不相交查询"）。
//     · 窗口计数：每个节点挂子树内所有超块 s[0..2] 的按位与 andS / 按位或 orS。
//         - 全冲突剪枝：若 (U[0]&andS[2])|(U[1]&andS[1])|(U[2]&andS[0]) != 0，
//           则子树内每个超块都至少命中一个窗口条件 ⇒ 整段跳过。
//         - 全相容速路：若 U[0]&orS[2]==U[1]&orS[1]==U[2]&orS[0]==0，
//           则子树内所有超块窗口相容 ⇒ 跳过叶子逐个窗口判定。
//     这补全了当年 k>=2 禁用 trie 时缺失的窗口表达能力。
//
// 【正确性】trie 查询返回的超块集合与线性版两跳完全相同（逐叶复核 com 与 s），
//   trie 只改变"访问顺序/剪枝",不改变通过集。TRIE=0 可切回线性版同二进制对拍。
//
// 运行: ./L3_trie <n> [线程数]
//   TRIE=1(默认) trie 路径 / TRIE=0 线性路径；
//   STAT=1 诊断；START/STRIDE/CKPT 切分与检查点；DCB/DCS 块深；SYM=0 关约化。
// ============================================================
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#include <thread>
#include <atomic>
#include <chrono>
#include <cstring>
#include <algorithm>
#include <mutex>
#include <string>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__AVX2__)
#include <immintrin.h>
#endif
using namespace std;
typedef uint64_t u64;
typedef uint32_t u32;
typedef uint8_t  u8;

static const int K = 3;                  // 固化：range-3 leprechaun
static int N, M, FULLMASK;
static u64 m1, m2;
static int lo1, lo2, S2, KEYBITS;
static int dcSuper, dcBlock;
static int USE_SIMD = 1;
static int STAT = 0;                     // STAT=1 时逐任务记录诊断量
static int TRIE = 1;                     // 1=trie 节点挂窗口计数路径；0=线性两跳路径
static int FLAT = 0;                     // 1=迭代显式栈 trie；0=递归 trie
static u32 WK[4][32];                    // WK[j][c] = { c-j .. c+j } 内的列（j≤3）

// ---------------- 检查点 / 任务切分 ----------------
// START/STRIDE: 任务按 i%STRIDE==START 切分，便于多机分摊
// CKPT: 检查点文件路径；每完成 CHECK_EVERY 个任务原子落盘一次（含已完成 subtotal）
static int START_TASK = 0, STRIDE_TASK = 1;
static const char *CKPT = nullptr;
static const int CHECK_EVERY = 2000;
static mutex gCkptMu;

// ---------------- 逐任务诊断 ----------------
struct TaskStat {
    u64 keys;      // 本任务建表键数
    u64 blk;       // 本任务块测试数
    u64 qry;       // 本任务查询数
    u64 scans;     // 本任务扫描键数
    u64 wt;        // 轨道权重
    u64 idx;       // 任务序号
};

static inline u64 rawKey(u64 a1, u64 a2)
{
    return (((a1 & m1) >> lo1) << S2) | ((a2 & m2) >> lo2);
}

struct ZBlock { u64 com; u32 beg, end; };              // 16B
struct ZSuper { u64 com; u32 b0, b1; u32 s[3]; };      // 32B（s[j]=S_j，j<k）
struct Node   { u32 ch[2]; u64 cnt; };                 // 16B（原 trie，未用）

// trie 节点：按超块 com 的位组织；节点挂窗口键 s[0..2] 的按位与/或聚合
//   andS[j] = 子树内所有超块 s[j] 的按位与；orS[j] = 按位或
//   leafMask = 该叶子对应超块在 zsup 中的下标（若多个超块 com 相同，串成链）
struct TNode {
    u32 ch[2];          // 子节点下标，0=空（根固定为 1）
    u32 supIdx;         // 叶子：超块下标；内部节点=0xFFFFFFFF
    u32 nextSame;       // com 相同的下一个超块（同叶链）
    u32 andS[3], orS[3];// 子树窗口键聚合（仅统计用，判定在叶子逐个做）
};
// 说明：为正确性稳妥，窗口"全冲突/全相容"仅在叶子精确复核，
//       节点聚合只用于统计"可剪枝子树数"。后续若证明可靠再启用节点级剪枝。

struct Ctx {
    vector<u64>    keys;
    vector<ZBlock> zblk;
    vector<ZSuper> zsup;
    vector<Node>   pool;
    vector<TNode>  tr;              // trie 池
    vector<u32>    supNext;         // 同 com 超块链（按 zsup 下标索引），0xFFFFFFFF=链尾
    u64 cnt = 0, queries = 0, nk = 0, nodeMax = 0;
    u64 blk = 0, blkSkip = 0, scans = 0;
    u64 dSkip = 0;   // 超块层对角跳（S.com & auKey），按块数nb累加
    u64 kSkip = 0;   // 超块层窗口跳（U[i]&S.s[2-i]），按块数nb累加
    u64 bSkip = 0;   // 块层对角跳（zblk[b].com & auKey），按块数累加
    u64 zsupMax = 0, zblkMax = 0, keysMax = 0;
    // trie 统计
    u64 trNodes = 0;     // trie 节点总数（建表后）
    u64 trVisit = 0;     // 单查询访问的节点数累计
    u64 trLeafHit = 0;   // 到达叶子的累计次数（=对角不相交的超块访问次数）
    u64 trLeafPass = 0;  // 叶子窗口复核后通过的累计次数
    u64 trWinPruneNode = 0; // 节点级窗口聚合可整段剪的次数（统计用）
    u64 trWinPassNode = 0;  // 节点级窗口聚合可整段通过的次数（统计用）
};

// ---------------- 叶扫描 ----------------
static inline u64 scanScalar(const u64 *kp, size_t n, u64 auKey)
{
    u64 r = 0;
    for (size_t t = 0; t < n; t++) r += ((kp[t] & auKey) == 0);
    return r;
}

static inline u64 scanVec(const u64 *kp, size_t n, u64 auKey)
{
    u64 r = 0; size_t t = 0;
#if defined(__ARM_NEON)
    uint64x2_t vm = vdupq_n_u64(auKey);
    uint64x2_t vz = vdupq_n_u64(0);
    uint64x2_t a0 = vz, a1 = vz;
    for (; t + 4 <= n; t += 4) {
        uint64x2_t v0 = vld1q_u64(kp + t);
        uint64x2_t v1 = vld1q_u64(kp + t + 2);
        a0 = vsubq_u64(a0, vceqq_u64(vandq_u64(v0, vm), vz));
        a1 = vsubq_u64(a1, vceqq_u64(vandq_u64(v1, vm), vz));
    }
    for (; t + 2 <= n; t += 2)
        a0 = vsubq_u64(a0, vceqq_u64(vandq_u64(vld1q_u64(kp + t), vm), vz));
    r = vgetq_lane_u64(a0, 0) + vgetq_lane_u64(a0, 1)
      + vgetq_lane_u64(a1, 0) + vgetq_lane_u64(a1, 1);
#elif defined(__AVX2__)
    __m256i vm = _mm256_set1_epi64x((long long)auKey);
    __m256i vz = _mm256_setzero_si256();
    for (; t + 4 <= n; t += 4) {
        __m256i v = _mm256_loadu_si256((const __m256i *)(kp + t));
        __m256i a = _mm256_and_si256(v, vm);
        __m256i e = _mm256_cmpeq_epi64(a, vz);
        r += (u64)__builtin_popcountll((unsigned)_mm256_movemask_pd(_mm256_castsi256_pd(e)));
    }
#endif
    for (; t < n; t++) r += ((kp[t] & auKey) == 0);
    return r;
}

static inline u64 scanKeys(const u64 *kp, size_t n, u64 auKey)
{
    return USE_SIMD ? scanVec(kp, n, auKey) : scanScalar(kp, n, auKey);
}

// ---------------- trie：对角键索引 + 节点挂窗口聚合 ----------------
static inline void trieReset(Ctx &c)
{
    c.tr.clear();
    c.tr.push_back(TNode());   // 0 = 哨兵/空
    c.tr.push_back(TNode());   // 1 = 根
    for (int j = 0; j < 3; j++) { c.tr[1].andS[j] = 0xFFFFFFFFu; c.tr[1].orS[j] = 0; }
    c.tr[1].supIdx = 0;
}

// 插入一个超块的 com；s[0..2] 沿路径聚合到 andS/orS
static inline void trieIns(Ctx &c, u64 com, u32 supIdx, const u32 *s)
{
    u32 nd = 1;
    // 节点窗口聚合：新超块先在本路径每个节点累积
    for (int j = 0; j < 3; j++) { c.tr[nd].andS[j] &= s[j]; c.tr[nd].orS[j] |= s[j]; }
    for (int b = KEYBITS - 1; b >= 0; b--) {
        int bit = (com >> b) & 1ull;
        u32 nxt = c.tr[nd].ch[bit];
        if (!nxt) {
            nxt = (u32)c.tr.size();
            c.tr.push_back(TNode());
            c.tr[nxt].supIdx = 0xFFFFFFFFu;              // 非叶：无直接超块
            for (int j = 0; j < 3; j++) { c.tr[nxt].andS[j] = 0xFFFFFFFFu; c.tr[nxt].orS[j] = 0; }
            c.tr[nd].ch[bit] = nxt;
        }
        nd = nxt;
        for (int j = 0; j < 3; j++) { c.tr[nd].andS[j] &= s[j]; c.tr[nd].orS[j] |= s[j]; }
    }
    // 叶子：同 com 的超块串成链
    u32 head = c.tr[nd].supIdx;
    if (head == 0xFFFFFFFFu) head = 0xFFFFFFFEu;         // 标记已用
    c.supNext[supIdx] = (head < 0xFFFFFFFEu) ? head : 0xFFFFFFFFu;
    c.tr[nd].supIdx = supIdx;
    // 注意：首个超块时 head=0xFFFFFFFE，supNext[first]=0xFFFFFFFF（链尾），正确。
}

// 节点级窗口剪枝判定：
//   全冲突：∃ j, U[j] & andS[map[j]] != 0  ⇒ 子树所有超块窗口冲突
//   全相容：∀ j, U[j] & orS[map[j]] == 0   ⇒ 子树所有超块窗口相容
// 映射：U[0]↔s[2], U[1]↔s[1], U[2]↔s[0]（与线性版 joinOne 一致）
static inline bool trNodeAllConflict(const TNode &nd, const u32 *U)
{
    return (U[0] & nd.andS[2]) || (U[1] & nd.andS[1]) || (U[2] & nd.andS[0]);
}
static inline bool trNodeAllCompatible(const TNode &nd, const u32 *U)
{
    return !(U[0] & nd.orS[2]) && !(U[1] & nd.orS[1]) && !(U[2] & nd.orS[0]);
}

static u64 trieWalk(Ctx &c, u32 nd, int b, u64 auKey, const u32 *U, bool winPrune)
{
    if (!nd) return 0;
    ++c.trVisit;
    const TNode &node = c.tr[nd];
    if (winPrune && trNodeAllConflict(node, U)) { ++c.trWinPruneNode; return 0; }
    if (winPrune && trNodeAllCompatible(node, U)) ++c.trWinPassNode;  // 统计全相容速路潜力
    if (b < 0) {
        // 叶子：逐个超块精确复核（对角由 trie 保证，仍复核 com 保险）
        u64 local = 0;
        const u64 *kp = c.keys.data();
        u32 sp = node.supIdx;
        while (sp < 0xFFFFFFFEu) {
            ++c.trLeafHit;
            const ZSuper &S = c.zsup[sp];
            u32 nb = S.b1 - S.b0;
            if (S.com & auKey) { c.blk += nb; c.blkSkip += nb; c.dSkip += nb; sp = c.supNext[sp]; continue; }
            if ((U[0] & S.s[2]) || (U[1] & S.s[1]) || (U[2] & S.s[0])) {
                c.blk += nb; c.blkSkip += nb; c.kSkip += nb; sp = c.supNext[sp]; continue;
            }
            ++c.trLeafPass;
            for (u32 bt = S.b0; bt < S.b1; bt++) {
                ++c.blk;
                if (c.zblk[bt].com & auKey) { ++c.blkSkip; ++c.bSkip; continue; }
                u32 e0 = c.zblk[bt].end, b0 = c.zblk[bt].beg;
                c.scans += e0 - b0;
                local += scanKeys(kp + b0, e0 - b0, auKey);
            }
            sp = c.supNext[sp];
        }
        return local;
    }
    // 对角剪枝：auKey 第 b 位=1 ⇒ com 该位必须=0 ⇒ 只走 ch[0]
    u64 r = 0;
    if ((auKey >> b) & 1ull) {
        r = trieWalk(c, node.ch[0], b - 1, auKey, U, winPrune);
    } else {
        r = trieWalk(c, node.ch[0], b - 1, auKey, U, winPrune);
        r += trieWalk(c, node.ch[1], b - 1, auKey, U, winPrune);
    }
    return r;
}

static inline u64 trieJoin(Ctx &c, u64 auKey, const u32 *U)
{
    if (FLAT) {
        // 迭代版：显式栈避免递归调用开销；DFS 顺序与递归版一致
        struct Fr { u32 nd; int b; };
        Fr stk[64]; int top = 0;
        stk[top++] = {1, KEYBITS - 1};
        u64 local = 0;
        const u64 *kp = c.keys.data();
        while (top) {
            Fr f = stk[--top];
            u32 nd = f.nd; int b = f.b;
            if (!nd) continue;
            ++c.trVisit;
            const TNode &node = c.tr[nd];
            if (trNodeAllConflict(node, U)) { ++c.trWinPruneNode; continue; }
            if (trNodeAllCompatible(node, U)) ++c.trWinPassNode;
            if (b < 0) {
                u32 sp = node.supIdx;
                while (sp < 0xFFFFFFFEu) {
                    ++c.trLeafHit;
                    const ZSuper &S = c.zsup[sp];
                    u32 nb = S.b1 - S.b0;
                    if (S.com & auKey) { c.blk += nb; c.blkSkip += nb; c.dSkip += nb; sp = c.supNext[sp]; continue; }
                    if ((U[0] & S.s[2]) || (U[1] & S.s[1]) || (U[2] & S.s[0])) {
                        c.blk += nb; c.blkSkip += nb; c.kSkip += nb; sp = c.supNext[sp]; continue;
                    }
                    ++c.trLeafPass;
                    for (u32 bt = S.b0; bt < S.b1; bt++) {
                        ++c.blk;
                        if (c.zblk[bt].com & auKey) { ++c.blkSkip; ++c.bSkip; continue; }
                        u32 e0 = c.zblk[bt].end, b0 = c.zblk[bt].beg;
                        c.scans += e0 - b0;
                        local += scanKeys(kp + b0, e0 - b0, auKey);
                    }
                    sp = c.supNext[sp];
                }
                continue;
            }
            // 先压 ch[1] 后压 ch[0]（栈 LIFO，先处理 ch[0]），且 auKey 该位=1 时跳过 ch[1]
            if (((auKey >> b) & 1ull) == 0 && node.ch[1]) stk[top++] = {node.ch[1], b - 1};
            if (node.ch[0]) stk[top++] = {node.ch[0], b - 1};
        }
        return local;
    }
    return trieWalk(c, 1, KEYBITS - 1, auKey, U, true);
}

// 距离 ≤ 3 的禁列掩码
static inline u32 badMask(int cp1, int cp2, int cp3)
{
    u32 b = 0;
    // K=3：距离 ≤3 的行产生窗口约束；cp_i 是距离 i 的行
    if (cp1 >= 0) b |= WK[3][cp1];
    if (cp2 >= 0) b |= WK[3][cp2];
    if (cp3 >= 0) b |= WK[3][cp3];
    return b;
}

// ---------------- 下半枚举 ----------------
static void dfsDown(Ctx &c, int row, int colMask, int ld, int rd, int allowed,
                    u64 a1, u64 a2, int cp1, int cp2, int cp3)
{
    if (row == dcSuper) {
        ZSuper z;
        z.com = rawKey(a1, a2);
        z.b0 = (u32)c.zblk.size();
        z.b1 = 0;
        // cp1=最近行(dcSuper-1), cp2, cp3=最远行(dcSuper-3)
        // S_j=⋃_{t=0}^{j}W3[p_t]：s[0]=W3[cp3](最远), s[1]=+W3[cp2], s[2]=+W3[cp1](最近)
        u32 cum = 0;
        if (cp3 >= 0) cum |= WK[3][cp3];
        z.s[0] = cum;
        if (cp2 >= 0) cum |= WK[3][cp2];
        z.s[1] = cum;
        if (cp1 >= 0) cum |= WK[3][cp1];
        z.s[2] = cum;
        c.zsup.push_back(z);
        // trie：即时插入该超块（含窗口聚合）；supNext 与 zsup 同步增长
        c.supNext.push_back(0xFFFFFFFFu);
        if (TRIE) trieIns(c, z.com, (u32)(c.zsup.size() - 1), z.s);

        int avail = allowed & ~(colMask | ld | rd);
        avail &= ~(int)badMask(cp1, cp2, cp3);
        while (avail) {
            int bit = avail & (-avail); avail ^= bit;
            int col = __builtin_ctz(bit);
            dfsDown(c, row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1, allowed,
                    a1 | (1ull << (row - col + N - 1)), a2 | (1ull << (row + col)),
                    col, cp1, cp2);
        }
        c.zsup.back().b1 = (u32)c.zblk.size();
        return;
    }
    if (row == dcBlock) {
        c.zblk.push_back({ rawKey(a1, a2), (u32)c.keys.size(), 0 });
        int avail = allowed & ~(colMask | ld | rd);
        avail &= ~(int)badMask(cp1, cp2, cp3);
        while (avail) {
            int bit = avail & (-avail); avail ^= bit;
            int col = __builtin_ctz(bit);
            dfsDown(c, row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1, allowed,
                    a1 | (1ull << (row - col + N - 1)), a2 | (1ull << (row + col)),
                    col, cp1, cp2);
        }
        c.zblk.back().end = (u32)c.keys.size();
        return;
    }
    if (row == N) {
        c.keys.push_back(rawKey(a1, a2));
        c.nk++;
        return;
    }
    int avail = allowed & ~(colMask | ld | rd);
    avail &= ~(int)badMask(cp1, cp2, cp3);
    while (avail) {
        int bit = avail & (-avail); avail ^= bit;
        int col = __builtin_ctz(bit);
        dfsDown(c, row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1, allowed,
                a1 | (1ull << (row - col + N - 1)), a2 | (1ull << (row + col)),
                col, cp1, cp2);
    }
}

// ---------------- 拼接 ----------------
static inline u64 joinOne(Ctx &c, u64 a1, u64 a2, const u32 *U)
{
    u64 auKey = rawKey(a1, a2);
    ++c.queries;
    if (TRIE) return trieJoin(c, auKey, U);   // trie 路径：对角剪枝 + 节点窗口聚合
    const u64 *kp = c.keys.data();
    u64 local = 0;
    for (size_t sp = 0; sp < c.zsup.size(); sp++) {
        const ZSuper &S = c.zsup[sp];
        u32 nb = S.b1 - S.b0;
        // 第一跳：超块对角公共键
        if (S.com & auKey) { c.blk += nb; c.blkSkip += nb; c.dSkip += nb; continue; }
        // 第二跳：K=3 跨缝窗口，i=0 查 S_2、i=1 查 S_1、i=2 查 S_0
        if ((U[0] & S.s[2]) || (U[1] & S.s[1]) || (U[2] & S.s[0])) {
            c.blk += nb; c.blkSkip += nb; c.kSkip += nb; continue;
        }
        for (u32 b = S.b0; b < S.b1; b++) {
            ++c.blk;
            // 第三跳：块层对角公共键
            if (c.zblk[b].com & auKey) { ++c.blkSkip; ++c.bSkip; continue; }
            u32 e0 = c.zblk[b].end, b0 = c.zblk[b].beg;
            c.scans += e0 - b0;
            local += scanKeys(kp + b0, e0 - b0, auKey);
        }
    }
    return local;
}

// ---------------- 上半枚举 ----------------
static void collectUp(Ctx &c, int row, int rowEnd, int colMask, int ld, int rd,
                      int allowed, u64 a1, u64 a2, u64 base1, u64 base2,
                      int cp1, int cp2, int cp3)
{
    if (row == rowEnd) {
        if ((a1 & base1) | (a2 & base2)) return;
        u32 U[3] = {
            cp1 >= 0 ? (u32)(1u << cp1) : 0u,
            cp2 >= 0 ? (u32)(1u << cp2) : 0u,
            cp3 >= 0 ? (u32)(1u << cp3) : 0u
        };
        c.cnt += joinOne(c, a1, a2, U);
        return;
    }
    int avail = allowed & ~(colMask | ld | rd);
    avail &= ~(int)badMask(cp1, cp2, cp3);   // 上半内部窗口约减
    while (avail) {
        int bit = avail & (-avail); avail ^= bit;
        int col = __builtin_ctz(bit);
        collectUp(c, row + 1, rowEnd, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1, allowed,
                  a1 | (1ull << (row - col + N - 1)), a2 | (1ull << (row + col)), base1, base2,
                  col, cp1, cp2);
    }
}

static void solveEven(Ctx &c, u64 Smask)
{
    int Lmask = (int)(FULLMASK ^ Smask);
    c.keys.clear(); c.zblk.clear(); c.zsup.clear(); c.supNext.clear();
    if (TRIE) trieReset(c);
    dfsDown(c, M, 0, 0, 0, Lmask, 0, 0, -1, -1, -1);
    if (TRIE) c.trNodes = c.tr.size();
    if (c.pool.size() > c.nodeMax) c.nodeMax = c.pool.size();
    if (c.zsup.size() > c.zsupMax) c.zsupMax = c.zsup.size();
    if (c.zblk.size() > c.zblkMax) c.zblkMax = c.zblk.size();
    if (c.keys.size() > c.keysMax) c.keysMax = c.keys.size();
    c.cnt = 0;
    collectUp(c, 0, M, 0, 0, 0, (int)Smask, 0, 0, 0, 0, -1, -1, -1);
}

static void solveOdd(Ctx &c, u64 Smask)
{
    // Smask = S'：上半 M+1 行的列集；下半列集 D = [N]\S'（大小 M）
    int Lmask = (int)(FULLMASK ^ Smask);
    c.keys.clear(); c.zblk.clear(); c.zsup.clear(); c.supNext.clear();
    if (TRIE) trieReset(c);
    // 建表时中心行尚未确定：colMask/ld/rd 从 0 起，cp 从 -1 起。
    // 中心行列约束由 D 排除、对角约束由 auKey 捕获、窗口约束由查询侧 U[0] 判定。
    dfsDown(c, M + 1, 0, 0, 0, Lmask, 0, 0, -1, -1, -1);
    if (TRIE) c.trNodes = c.tr.size();
    if (c.pool.size() > c.nodeMax) c.nodeMax = c.pool.size();
    if (c.zsup.size() > c.zsupMax) c.zsupMax = c.zsup.size();
    if (c.zblk.size() > c.zblkMax) c.zblkMax = c.zblk.size();
    if (c.keys.size() > c.keysMax) c.keysMax = c.keys.size();
    c.cnt = 0;
    // 上半枚举到 M+1 行（含中心行 M）；base1/base2=0，中心行对角并入 a1/a2
    collectUp(c, 0, M + 1, 0, 0, 0, (int)Smask, 0, 0, 0, 0, -1, -1, -1);
}

// ---------------- G4 轨道约化 ----------------
static inline u64 revN(u64 x)
{
    u64 r = 0;
    for (int i = 0; i < N; i++) if ((x >> i) & 1) r |= 1ull << (N - 1 - i);
    return r;
}

struct Task { int w; u64 Smask; int wt; };

static vector<Task> enumReps()
{
    vector<Task> reps;
    if ((N & 1) == 0) {
        u64 S = (1ull << M) - 1;
        const u64 lim = 1ull << N;
        while (S < lim) {
            u64 cc = (u64)FULLMASK ^ S;
            u64 mS = revN(S), mC = revN(cc);
            u64 best = S;
            if (cc < best) best = cc;
            if (mS < best) best = mS;
            if (mC < best) best = mC;
            if (S == best) {
                int wt = 1;
                if (cc != S) wt++;
                if (mS != S && mS != cc) wt++;
                if (mC != S && mC != cc && mC != mS) wt++;
                reps.push_back({ -1, S, wt });
            }
            u64 t = S | (S - 1);
            S = (t + 1) | (((~t & -~t) - 1) >> (__builtin_ctzll(S) + 1));
        }
    } else {
        // 优化后：任务 = S'（从 [N] 中选 M+1 列，上半含中心行），无 w 维度。
        // 关键：上半 M+1 行、下半 M 行，切分上下不对称 ⇒ 垂直镜像 V 不封闭
        //（V 后新上半列集 = {w}∪D，依赖中心行列 w，不再是同类任务），
        // 故 G4 中只有列反序 H 可用：S' ↔ revN(S')，约化率 /2。
        // 恰好 C(N,M+1)/2 = C(N+1,(N+1)/2)/4，奇偶任务数完全相等。
        const u64 lim = 1ull << N;
        u64 Sp = (1ull << (M + 1)) - 1;
        while (Sp < lim) {
            u64 kC = revN(Sp);
            if (Sp <= kC) {
                int wt = (kC == Sp) ? 1 : 2;
                reps.push_back({ -1, Sp, wt });
            }
            u64 t = Sp | (Sp - 1);
            Sp = (t + 1) | (((~t & -~t) - 1) >> (__builtin_ctzll(Sp) + 1));
        }
    }
    return reps;
}

static void solveTask(Task t, Ctx &c)
{
    // 优化后奇数任务的 w 恒为 -1，与偶数同形；按 N 奇偶分派
    if (N & 1) solveOdd(c, t.Smask);
    else       solveEven(c, t.Smask);
}

// ---------------- 检查点落盘 / 读取 ----------------
// 文件格式（二进制）：
//   header: int magic,n,k,START,STRIDE,sliceLen  (24B)
//   done:   sliceLen 字节
//   contrib: sliceLen 个 u64
static const int CKPT_MAGIC = 0x52414B43;  // "RAKC"

static void writeCkpt(const char *path, const vector<u8> &done,
                      const vector<u64> &contrib)
{
    if (!path) return;
    lock_guard<mutex> g(gCkptMu);
    string tmp = string(path) + ".tmp";
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return;
    int hdr[6] = { CKPT_MAGIC, N, K, START_TASK, STRIDE_TASK, (int)done.size() };
    fwrite(hdr, sizeof(int), 6, f);
    if (!done.empty()) fwrite(done.data(), 1, done.size(), f);
    if (!contrib.empty()) fwrite(contrib.data(), sizeof(u64), contrib.size(), f);
    fclose(f);
    rename(tmp.c_str(), path);
}

// 返回 sliceLen（成功读取）；0 表示无有效检查点
static size_t readCkpt(const char *path, vector<u8> &done, vector<u64> &contrib)
{
    if (!path) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    int hdr[6] = {0};
    if (fread(hdr, sizeof(int), 6, f) != 6) { fclose(f); return 0; }
    if (hdr[0] != CKPT_MAGIC || hdr[1] != N || hdr[2] != K ||
        hdr[3] != START_TASK || hdr[4] != STRIDE_TASK || hdr[5] < 0) {
        fclose(f); return 0;
    }
    size_t len = (size_t)hdr[5];
    done.assign(len, 0);
    contrib.assign(len, 0);
    if (len) {
        if (fread(done.data(), 1, len, f) != len) { fclose(f); done.clear(); contrib.clear(); return 0; }
        if (fread(contrib.data(), sizeof(u64), len, f) != len) { fclose(f); done.clear(); contrib.clear(); return 0; }
    }
    fclose(f);
    return len;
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
    if (argc < 2) { fprintf(stderr, "usage: %s <n> [threads]   (range-3 leprechaun)\n", argv[0]); return 1; }
    N = atoi(argv[1]);
    if (N < 4 || N > 30) { fprintf(stderr, "n must be in [4,30]\n"); return 1; }
    FULLMASK = (N >= 31) ? -1 : ((1 << N) - 1);
    M = N / 2;

    int lo, hi;
    if ((N & 1) == 0) { lo = M; hi = 3 * M - 2; }
    else {
        // 中心行并入上半：中心行 (M,w) 的 a1 位=3M-w、a2 位=M+w（w∈[0,2M]）
        // 必须完整落入 key 掩码，否则对角冲突漏判——原版用 base1/base2 直查不经截断。
        lo = M; hi = 3 * M;
    }
    m1 = m2 = 0;
    for (int p = lo; p <= hi; p++) { m1 |= 1ull << p; m2 |= 1ull << p; }
    lo1 = lo2 = lo;
    S2 = hi - lo + 1; KEYBITS = 2 * S2;

    // W_3 表（j=0..3）
    for (int j = 0; j <= K; j++)
        for (int c = 0; c < N; c++) {
            u32 msk = 0;
            for (int d = -j; d <= j; d++) { int t = c + d; if (t >= 0 && t < N) msk |= 1u << t; }
            WK[j][c] = msk;
        }

    if (getenv("STAT") && atoi(getenv("STAT")) == 1) STAT = 1;
    if (getenv("TRIE") && atoi(getenv("TRIE")) == 0) TRIE = 0;
    if (getenv("FLAT") && atoi(getenv("FLAT")) == 1) FLAT = 1;
    if (getenv("START")) START_TASK = atoi(getenv("START"));
    if (getenv("STRIDE")) STRIDE_TASK = atoi(getenv("STRIDE"));
    if (STRIDE_TASK < 1) STRIDE_TASK = 1;
    if (START_TASK < 0 || START_TASK >= STRIDE_TASK) START_TASK = 0;
    CKPT = getenv("CKPT");

    int dStart = (N & 1) ? M + 1 : M;
    dcSuper = dStart + K;      // K=3：超块覆盖下半前 3 行
    dcBlock = dcSuper + 3;
    if (getenv("DCB")) dcBlock = atoi(getenv("DCB"));
    if (getenv("DCS")) dcSuper = atoi(getenv("DCS"));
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
    } else if ((N & 1) == 0) {
        vector<u64> combos;
        genCombos(1, M - 1, 1ull, combos);
        for (u64 S : combos) tasks.push_back({-1, S, 2});
    } else {
        // 无约化：直接枚举全部 S'（从 [N] 中选 M+1 列），每任务权重 1
        vector<u64> combos;
        genCombos(0, M + 1, 0, combos);
        for (u64 S : combos) tasks.push_back({-1, S, 1});
    }

    // ---- 任务切分：本进程只处理全局索引 i%STRIDE==START 的任务 ----
    // 切片内局部索引 j=0..sliceLen-1，对应全局任务 tasks[START + j*STRIDE]
    size_t sliceLen = (tasks.size() + STRIDE_TASK - 1 - START_TASK) / STRIDE_TASK;
    vector<u8> done;
    vector<u64> contrib;
    size_t loaded = readCkpt(CKPT, done, contrib);
    bool resumed = (loaded == sliceLen);
    if (!resumed) { done.assign(sliceLen, 0); contrib.assign(sliceLen, 0); }
    u64 total = 0;
    for (size_t j = 0; j < sliceLen; j++) if (done[j]) total += contrib[j];
    size_t doneCount = 0;
    for (size_t j = 0; j < sliceLen; j++) if (done[j]) doneCount++;
    fprintf(stderr, "SLICE start=%d stride=%d len=%zu resumed=%s done=%zu contrib=%llu\n",
            START_TASK, STRIDE_TASK, sliceLen, resumed ? "yes" : "no", doneCount,
            (unsigned long long)total);

    auto t0 = chrono::steady_clock::now();

    atomic<size_t> next(0);
    vector<u64> threadCnt(nthreads, 0);
    atomic<u64> tQ(0), tK(0), tNM(0), tBlk(0), tSkip(0), tScan(0), tKS(0);
    atomic<u64> tDSkip(0), tBSkip(0);   // 对角超块跳 / 块层跳 分类计数
    atomic<u64> tZsupMax(0), tZblkMax(0), tKeysMax(0);
    atomic<u64> tTrNodes(0), tTrVisit(0), tTrLeafHit(0), tTrLeafPass(0), tTrWinPrune(0), tTrWinPass(0);
    vector<vector<TaskStat>> perThread(nthreads);
    if (STAT) for (auto &v : perThread) v.clear();
    atomic<size_t> doneSeq(0);   // 已完成计数，用于周期性落盘
    vector<thread> pool;
    for (int t = 0; t < nthreads; t++) {
        pool.emplace_back([&, t]() {
            Ctx c;
            for (;;) {
                size_t j = next.fetch_add(1);
                if (j >= sliceLen) break;
                if (done[j]) continue;               // 断点续跑：跳过已完成
                size_t gi = START_TASK + j * STRIDE_TASK;
                Task task = tasks[gi];
                u64 bk = c.nk, bb = c.blk, bq = c.queries, bs = c.scans;
                solveTask(task, c);
                u64 val = c.cnt * (u64)task.wt;
                if (STAT) perThread[t].push_back({
                    c.nk - bk, c.blk - bb, c.queries - bq, c.scans - bs,
                    (u64)task.wt, (u64)gi });
                contrib[j] = val;
                done[j] = 1;
                threadCnt[t] += val;
                // 周期性检查点：每 CHECK_EVERY 个新完成任务落盘一次
                if (CKPT && (doneSeq.fetch_add(1) + 1) % CHECK_EVERY == 0)
                    writeCkpt(CKPT, done, contrib);
            }
            tQ.fetch_add(c.queries); tK.fetch_add(c.nk);
            tBlk.fetch_add(c.blk); tSkip.fetch_add(c.blkSkip); tScan.fetch_add(c.scans);
            tKS.fetch_add(c.kSkip); tDSkip.fetch_add(c.dSkip); tBSkip.fetch_add(c.bSkip);
            if (c.nodeMax > tNM.load()) tNM.store(c.nodeMax);
            if (c.zsupMax > tZsupMax.load()) tZsupMax.store(c.zsupMax);
            if (c.zblkMax > tZblkMax.load()) tZblkMax.store(c.zblkMax);
            if (c.keysMax > tKeysMax.load()) tKeysMax.store(c.keysMax);
            if (c.trNodes > tTrNodes.load()) tTrNodes.store(c.trNodes);
            tTrVisit.fetch_add(c.trVisit); tTrLeafHit.fetch_add(c.trLeafHit);
            tTrLeafPass.fetch_add(c.trLeafPass); tTrWinPrune.fetch_add(c.trWinPruneNode);
            tTrWinPass.fetch_add(c.trWinPassNode);
        });
    }
    for (auto &th : pool) th.join();
    // 用 contrib 汇总，避免重复计入续跑部分
    total = 0;
    for (size_t j = 0; j < sliceLen; j++) if (done[j]) total += contrib[j];
    if (CKPT) writeCkpt(CKPT, done, contrib);   // 最终落盘

    auto t1 = chrono::steady_clock::now();
    double sec = chrono::duration<double>(t1 - t0).count();
    u64 blkv = tBlk.load(), dsv = tDSkip.load(), ksv = tKS.load(), bsv = tBSkip.load();
    printf("RESULT n=%d k=%d count=%llu time=%.3f threads=%d tasks=%zu slice=%zu start=%d stride=%d keys=%llu keysPerTask=%.1f blk=%llu skip=%llu scans=%llu\n",
           N, K, (unsigned long long)total, sec, nthreads, tasks.size(),
           sliceLen, START_TASK, STRIDE_TASK,
           (unsigned long long)tK.load(),
           sliceLen ? (double)tK.load() / (double)sliceLen : 0.0,
           blkv, (unsigned long long)tSkip.load(), (unsigned long long)tScan.load());
    // 分类跳过率：dskip=超块对角跳, kskip=超块窗口跳, bskip=块层对角跳（三者之和=skip）
    printf("SKIPBREAK blk=%llu dskip=%llu (%.3f%%) kskip=%llu (%.3f%%) bskip=%llu (%.3f%%)\n",
           (unsigned long long)blkv, (unsigned long long)dsv,
           blkv ? 100.0 * dsv / blkv : 0.0,
           (unsigned long long)ksv, blkv ? 100.0 * ksv / blkv : 0.0,
           (unsigned long long)bsv, blkv ? 100.0 * bsv / blkv : 0.0);
    printf("SHAPE zsupMax=%llu zblkMax=%llu keysMax=%llu trie=%d\n",
           (unsigned long long)tZsupMax.load(), (unsigned long long)tZblkMax.load(),
           (unsigned long long)tKeysMax.load(), TRIE);
    if (TRIE) {
        u64 qry = tQ.load();
        printf("TRIE nodesMax=%llu visit=%llu visitPerQry=%.1f leafHit=%llu leafPass=%llu winPruneNode=%llu winPassNode=%llu\n",
               (unsigned long long)tTrNodes.load(), (unsigned long long)tTrVisit.load(),
               qry ? (double)tTrVisit.load() / (double)qry : 0.0,
               (unsigned long long)tTrLeafHit.load(), (unsigned long long)tTrLeafPass.load(),
               (unsigned long long)tTrWinPrune.load(), (unsigned long long)tTrWinPass.load());
    }

    if (STAT) {
        vector<TaskStat> all;
        for (auto &v : perThread) all.insert(all.end(), v.begin(), v.end());
        // 分位数（按 keys / blk 排序，取加权视角用 raw）
        auto report = [&](const char *name, int field) {
            vector<u64> vals;
            vals.reserve(all.size());
            for (auto &s : all) vals.push_back(field == 0 ? s.keys : (field == 1 ? s.blk : s.qry));
            sort(vals.begin(), vals.end());
            size_t m = vals.size();
            if (!m) { printf("STAT %s empty\n", name); return; }
            auto q = [&](double p) -> u64 { return vals[min(m - 1, (size_t)(p * m))]; };
            double sum = 0; for (u64 v : vals) sum += (double)v;
            u64 mx = vals[m - 1];
            // top10 原始任务
            vector<size_t> ord(m);
            for (size_t i = 0; i < m; i++) ord[i] = i;
            sort(ord.begin(), ord.end(), [&](size_t a, size_t b) {
                u64 va = field == 0 ? all[a].keys : (field == 1 ? all[a].blk : all[a].qry);
                u64 vb = field == 0 ? all[b].keys : (field == 1 ? all[b].blk : all[b].qry);
                return va > vb; });
            printf("STAT %s n=%zu mean=%.1f p50=%llu p90=%llu p99=%llu max=%llu top1share=%.3f\n",
                   name, m, sum / m, (unsigned long long)q(0.50), (unsigned long long)q(0.90),
                   (unsigned long long)q(0.99), (unsigned long long)mx, mx / sum);
            printf("STAT %s top10: ", name);
            for (int j = 0; j < 10 && j < (int)m; j++) {
                auto &s = all[ord[j]];
                u64 v = field == 0 ? s.keys : (field == 1 ? s.blk : s.qry);
                printf("[idx%llu w%llu k%llu b%llu q%llu] ", (unsigned long long)s.idx,
                       (unsigned long long)s.wt, (unsigned long long)s.keys,
                       (unsigned long long)s.blk, (unsigned long long)s.qry);
                (void)v;
            }
            printf("\n");
        };
        report("keys", 0);
        report("blk", 1);
        report("qry", 2);
        // log2 直方图（keys）
        u64 hb[32] = {0};
        for (auto &s : all) { int b = 0; u64 v = s.keys; while (v >>= 1) b++; if (b > 31) b = 31; hb[b]++; }
        printf("STAT keys_log2_hist: ");
        for (int b = 0; b < 32; b++) if (hb[b]) printf("2^%d:%llu ", b, (unsigned long long)hb[b]);
        printf("\n");
    }
    return 0;
}
