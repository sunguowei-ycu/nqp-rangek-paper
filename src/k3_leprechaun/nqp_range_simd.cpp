// ============================================================
// nqp_range_center.cpp —— range-k 统一计数（奇数阶中心行并入上半版）
//
// 相对对照组 nqp_range.cpp 的唯一结构性改动：
//   奇数 n=2M+1 的任务由 (w,S) 改为 S'（上半 M+1 行的列集），
//   中心行的列/对角/窗口三类约束全部移到查询侧。
//   任务数 N*C(N-1,M)/4 -> C(N,M+1)/2（n=23 时 ÷6）；off 特判与 gW/gRowLo 守卫删除。
//   约化率由 /4 降为 /2：上半 M+1 行、下半 M 行上下不对称，垂直镜像 V 不封闭。
//   另将奇数 key 位范围扩为 [M,3M]，使中心行对角位不被 rawKey 截断（否则漏判）。
//
// 数学依据（range-k 定义）：
//   排列 π，d=|i-j|，Δ=|π(i)-π(j)|。
//   冲突 ⇔ (Δ = d) ∨ (d ≤ k ∧ Δ ≤ k)
//   对 d ≤ k：Δ = d ≤ k 已被 Δ ≤ k 包含 ⇒ 冲突 ⇔ Δ ≤ k
//
// 统一跨缝公式（本版核心）：
//   上半尾部行记作 M-i（i=0,1,...；奇数时 i=0 即中心行，偶数时 i=0 为行 M-1），
//   下半第一行记作 dStart+j（j=0,1,...；奇/偶 dStart=M+1/M）。
//   跨缝距离 d = i+j+1，约束 d≤K ⇔ j≤K-1-i。
//   令 S_j = ⋃_{t=0}^{j} W_k[p_t]（超块内存 K 个前缀并），则
//       冲突 ⇔ ∃ i∈[0,K-1]: q_i ∈ S_{K-1-i}
//   其中 q_i = 上半行 M-i 的列，U[i] = 1<<q_i。
//   偶数版原来的 off 分支（i=1..K, U[i-1]&S.s[K-i]）令 i'=i-1 即为上式。
//
// 三类约束的落地：
//   列冲突：下半列集 D=[N]\S' 自动不含上半任何列（含中心行）✓
//   对角冲突：上半（含中心行）对角位并入 auKey，由 com&auKey 捕获 ✓
//   窗口冲突：由上式 U[i]&S.s[K-1-i] 在超块层判定 ✓
//
// 编译: clang++ -O3 -std=c++17 -march=native -o nqp_range_center nqp_range_center.cpp
// 运行: RANGE=3 ./nqp_range_center <n> [线程数]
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

static int N, M, FULLMASK, K = 2;
static u64 m1, m2;
static int lo1, lo2, S2, KEYBITS;
static int dcSuper, dcBlock;
static int MODE_CAS = 1, MODE_TRIE = 0, USE_SIMD = 1;
static int STAT = 0;                     // STAT=1 时逐任务记录诊断量
static u32 WK[5][32];                    // WK[j][c] = { c-j .. c+j } 内的列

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
struct Node   { u32 ch[2]; u64 cnt; };                 // 16B

struct Ctx {
    vector<u64>    keys;
    vector<ZBlock> zblk;
    vector<ZSuper> zsup;
    vector<u64>    supCom;      // SIMD: 与 zsup 索引对应的 com 连续数组
    vector<Node>   pool;
    u64 cnt = 0, queries = 0, nk = 0, nodeMax = 0;
    u64 blk = 0, blkSkip = 0, scans = 0;
    u64 kSkip = 0;
    u64 zsupMax = 0, zblkMax = 0, keysMax = 0;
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

// ---------------- trie（仅 K=1 且 MODE=trie 时用） ----------------
static inline void trieReset(Ctx &c) { c.pool.assign(2, Node{{0, 0}, 0}); }

static inline void trieIns(Ctx &c, u64 key)
{
    u32 node = 1;
    for (int b = KEYBITS - 1; b >= 0; b--) {
        int bit = (int)((key >> b) & 1ull);
        u32 nxt = c.pool[node].ch[bit];
        if (nxt == 0) {
            nxt = (u32)c.pool.size();
            c.pool.push_back(Node{{0, 0}, 0});
            c.pool[node].ch[bit] = nxt;
        }
        c.pool[node].cnt++;
        node = nxt;
    }
    c.pool[node].cnt++;
}

static u64 trieQ(Ctx &c, u32 node, int b, u64 mk)
{
    if (node == 0) return 0;
    if (b < 0) return c.pool[node].cnt;
    const Node nd = c.pool[node];
    if ((mk >> b) & 1ull) return trieQ(c, nd.ch[0], b - 1, mk);
    u64 r = trieQ(c, nd.ch[0], b - 1, mk);
    if (nd.ch[1]) r += trieQ(c, nd.ch[1], b - 1, mk);
    return r;
}

// 距离 ≤ K 的禁列掩码（只有在 K>=2 时才有额外约束）
static inline u32 badMask(int cp1, int cp2, int cp3)
{
    u32 b = 0;
    // 只有距离 ≤ K 的行才产生 k-leaper 约束；cp_i 是距离 i 的行
    if (cp1 >= 0) b |= WK[K][cp1];
    if (K >= 2 && cp2 >= 0) b |= WK[K][cp2];
    if (K >= 3 && cp3 >= 0) b |= WK[K][cp3];
    return b;
}

// ---------------- 下半枚举 ----------------
static void dfsDown(Ctx &c, int row, int colMask, int ld, int rd, int allowed,
                    u64 a1, u64 a2, int cp1, int cp2, int cp3)
{
    if (MODE_CAS) {
        if (row == dcSuper) {
            ZSuper z;
            z.com = rawKey(a1, a2);
            z.b0 = (u32)c.zblk.size();
            z.b1 = 0;
            z.s[0] = z.s[1] = z.s[2] = 0;
            if (K >= 2) {
                // p_{K-1}=cp1（行 dcSuper-1）, p_{K-2}=cp2, p_{K-3}=cp3
                u32 cum = 0;
                for (int j = 0; j < K; j++) {
                    int cc = (j == K - 1) ? cp1 : (j == K - 2 ? cp2 : cp3);
                    if (cc >= 0) cum |= WK[K][cc];
                    z.s[j] = cum;
                }
            }
            c.zsup.push_back(z);

            int avail = allowed & ~(colMask | ld | rd);
            if (K >= 2) avail &= ~(int)badMask(cp1, cp2, cp3);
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
            if (K >= 2) avail &= ~(int)badMask(cp1, cp2, cp3);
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
    }
    if (row == N) {
        u64 k = rawKey(a1, a2);
        if (MODE_TRIE) trieIns(c, k); else c.keys.push_back(k);
        c.nk++;
        return;
    }
    int avail = allowed & ~(colMask | ld | rd);
    if (K >= 2) avail &= ~(int)badMask(cp1, cp2, cp3);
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
    if (MODE_TRIE) return trieQ(c, 1, KEYBITS - 1, auKey);

    const u64 *kp = c.keys.data();
    if (!MODE_CAS) {
        c.scans += c.keys.size();
        return scanKeys(kp, c.keys.size(), auKey);
    }
    u64 local = 0;
    const size_t ns = c.zsup.size();

    // 处理单个 com-通过的 superblock（窗口判定 + 块扫描）
    auto procPass = [&](const ZSuper &S) {
        u32 nb = S.b1 - S.b0;
        if (K >= 2) {
            int lim = K; if (lim > 3) lim = 3;
            int hit = 0;
            for (int i = 0; i < lim; i++)
                if (U[i] & S.s[K - 1 - i]) { hit = 1; break; }
            if (hit) { c.blk += nb; c.blkSkip += nb; ++c.kSkip; return; }
        }
        for (u32 b = S.b0; b < S.b1; b++) {
            ++c.blk;
            if (c.zblk[b].com & auKey) { ++c.blkSkip; continue; }
            u32 e0 = c.zblk[b].end, b0 = c.zblk[b].beg;
            c.scans += e0 - b0;
            local += scanKeys(kp + b0, e0 - b0, auKey);
        }
    };
    // com 挡掉的快速累加
    auto procBlocked = [&](size_t sp) {
        const ZSuper &S = c.zsup[sp];
        u32 nb = S.b1 - S.b0;
        c.blk += nb; c.blkSkip += nb;
    };

    const u64 *cp = c.supCom.data();
    size_t sp = 0;
#if defined(__ARM_NEON)
    // NEON: 一次判 2 个 superblock 的 com 是否与 auKey 不相交
    // pass ⇔ (com & auKey)==0。用 vceqq(vand,0) 得到每 lane 的 pass 掩码
    {
        uint64x2_t vm = vdupq_n_u64(auKey);
        uint64x2_t vz = vdupq_n_u64(0);
        for (; sp + 2 <= ns; sp += 2) {
            uint64x2_t cv = vld1q_u64(cp + sp);
            uint64x2_t pass = vceqq_u64(vandq_u64(cv, vm), vz);
            u64 p0 = vgetq_lane_u64(pass, 0);
            u64 p1 = vgetq_lane_u64(pass, 1);
            if (p0) procPass(c.zsup[sp]);     else procBlocked(sp);
            if (p1) procPass(c.zsup[sp + 1]); else procBlocked(sp + 1);
        }
    }
#elif defined(__AVX2__)
    {
        __m256i vm = _mm256_set1_epi64x((long long)auKey);
        __m256i vz = _mm256_setzero_si256();
        for (; sp + 4 <= ns; sp += 4) {
            __m256i cv = _mm256_loadu_si256((const __m256i *)(cp + sp));
            __m256i pass = _mm256_cmpeq_epi64(_mm256_and_si256(cv, vm), vz);
            unsigned mask = (unsigned)_mm256_movemask_pd(_mm256_castsi256_pd(pass));
            for (int e = 0; e < 4; e++) {
                if (mask & (1u << e)) procPass(c.zsup[sp + e]);
                else                   procBlocked(sp + e);
            }
        }
    }
#endif
    for (; sp < ns; sp++) {
        if (cp[sp] & auKey) procBlocked(sp);
        else                procPass(c.zsup[sp]);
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
    if (K >= 2) {
        // 中心行已并入上半：它与上半前 K 行的窗口约束由放中心行时的 badMask 施加，
        // 与下半的窗口约束由 joinOne 的 U[i]&S.s[K-1-i] 判定，无需 gW/gRowLo 守卫。
        avail &= ~(int)badMask(cp1, cp2, cp3);
    }
    while (avail) {
        int bit = avail & (-avail); avail ^= bit;
        int col = __builtin_ctz(bit);
        collectUp(c, row + 1, rowEnd, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1, allowed,
                  a1 | (1ull << (row - col + N - 1)), a2 | (1ull << (row + col)), base1, base2,
                  col, cp1, cp2);
    }
}

// 建表完成后，把 zsup 的 com 抽成连续数组（SIMD 友好）
static inline void buildSupCom(Ctx &c)
{
    c.supCom.resize(c.zsup.size());
    for (size_t i = 0; i < c.zsup.size(); i++) c.supCom[i] = c.zsup[i].com;
}

static void solveEven(Ctx &c, u64 Smask)
{
    int Lmask = (int)(FULLMASK ^ Smask);
    c.keys.clear(); c.zblk.clear(); c.zsup.clear();
    if (MODE_TRIE) trieReset(c);
    dfsDown(c, M, 0, 0, 0, Lmask, 0, 0, -1, -1, -1);
    buildSupCom(c);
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
    c.keys.clear(); c.zblk.clear(); c.zsup.clear();
    if (MODE_TRIE) trieReset(c);
    // 建表时中心行尚未确定：colMask/ld/rd 从 0 起，cp 从 -1 起。
    // 中心行列约束由 D 排除、对角约束由 auKey 捕获、窗口约束由查询侧 U[0] 判定。
    dfsDown(c, M + 1, 0, 0, 0, Lmask, 0, 0, -1, -1, -1);
    buildSupCom(c);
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
    if (argc < 2) { fprintf(stderr, "usage: RANGE=k %s <n> [threads]\n", argv[0]); return 1; }
    N = atoi(argv[1]);
    if (N < 4 || N > 30) { fprintf(stderr, "n must be in [4,30]\n"); return 1; }
    FULLMASK = (N >= 31) ? -1 : ((1 << N) - 1);
    M = N / 2;

    if (getenv("RANGE")) K = atoi(getenv("RANGE"));
    if (K < 1) K = 1; if (K > 4) K = 4;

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

    // W_k 表
    for (int j = 0; j <= K; j++)
        for (int c = 0; c < N; c++) {
            u32 msk = 0;
            for (int d = -j; d <= j; d++) { int t = c + d; if (t >= 0 && t < N) msk |= 1u << t; }
            WK[j][c] = msk;
        }

    const char *mode = getenv("MODE");
    if (mode && mode[0] == 'l') { MODE_CAS = 0; MODE_TRIE = 0; }
    else if (mode && mode[0] == 't') { MODE_CAS = 0; MODE_TRIE = 1; }
    if (getenv("SIMD") && atoi(getenv("SIMD")) == 0) USE_SIMD = 0;
    if (getenv("STAT") && atoi(getenv("STAT")) == 1) STAT = 1;
    if (getenv("START")) START_TASK = atoi(getenv("START"));
    if (getenv("STRIDE")) STRIDE_TASK = atoi(getenv("STRIDE"));
    if (STRIDE_TASK < 1) STRIDE_TASK = 1;
    if (START_TASK < 0 || START_TASK >= STRIDE_TASK) START_TASK = 0;
    CKPT = getenv("CKPT");
    if (K >= 2) { MODE_CAS = 1; MODE_TRIE = 0; }   // 超块层承载跨缝判定

    int dStart = (N & 1) ? M + 1 : M;
    dcBlock = dStart + 3;
    dcSuper = dcBlock - 1;
    if (K >= 2) { dcSuper = dStart + K; dcBlock = dcSuper + 3; }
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
    atomic<u64> tZsupMax(0), tZblkMax(0), tKeysMax(0);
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
            tKS.fetch_add(c.kSkip);
            if (c.nodeMax > tNM.load()) tNM.store(c.nodeMax);
            if (c.zsupMax > tZsupMax.load()) tZsupMax.store(c.zsupMax);
            if (c.zblkMax > tZblkMax.load()) tZblkMax.store(c.zblkMax);
            if (c.keysMax > tKeysMax.load()) tKeysMax.store(c.keysMax);
        });
    }
    for (auto &th : pool) th.join();
    // 用 contrib 汇总，避免重复计入续跑部分
    total = 0;
    for (size_t j = 0; j < sliceLen; j++) if (done[j]) total += contrib[j];
    if (CKPT) writeCkpt(CKPT, done, contrib);   // 最终落盘

    auto t1 = chrono::steady_clock::now();
    double sec = chrono::duration<double>(t1 - t0).count();
    printf("RESULT n=%d k=%d count=%llu time=%.3f threads=%d tasks=%zu slice=%zu start=%d stride=%d keys=%llu keysPerTask=%.1f blk=%llu skip=%llu kskip=%llu scans=%llu\n",
           N, K, (unsigned long long)total, sec, nthreads, tasks.size(),
           sliceLen, START_TASK, STRIDE_TASK,
           (unsigned long long)tK.load(),
           sliceLen ? (double)tK.load() / (double)sliceLen : 0.0,
           (unsigned long long)tBlk.load(), (unsigned long long)tSkip.load(),
           (unsigned long long)tKS.load(), (unsigned long long)tScan.load());
    printf("SHAPE zsupMax=%llu zblkMax=%llu keysMax=%llu\n",
           (unsigned long long)tZsupMax.load(), (unsigned long long)tZblkMax.load(),
           (unsigned long long)tKeysMax.load());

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
