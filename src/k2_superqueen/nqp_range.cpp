// ============================================================
// nqp_range.cpp —— range-k 皇后族统一计数（k=2 超皇后 / k=3 leprechaun）
//
// 与 nqp_superq.cpp 的关系：
//   外壳（键构造、三级前缀块、叶层扫描、NEON/AVX2、G4 约化）完全沿用；
//   只把「跨缝约束」从 k=2 手工写死的两条掩码，改成通用式。
//
// 数学依据（range-k 定义）：
//   排列 π，d=|i-j|，Δ=|π(i)-π(j)|。
//   冲突 ⇔ (Δ = d) ∨ (d ≤ k ∧ Δ ≤ k)
//   对 d ≤ k：Δ = d ≤ k 已被 Δ ≤ k 包含 ⇒ 冲突 ⇔ Δ ≤ k
//   故跨缝（两行距离 d ≤ k）判定只需：|Δc| ≤ k
//
// 通用式（这是本文件相对 k=2 版唯一的新东西）：
//   偶数 n，切缝 M-1|M。下半前 k 行 M..M+k-1 的列为 p_0..p_{k-1}，
//   上半后 k 行 M-1..M-k 的列为 q_1..q_k（q_i = 行 M-i 的列）。
//   跨缝行对 (M-i, M+j) 的距离 d = i+j，仅当 i+j ≤ k 时存在约束。
//   令 S_j = ⋃_{t=0}^{j} W_k[p_t]（超块内存 k 个前缀并），则
//       冲突 ⇔ ∃i: q_i ∈ S_{k-i}
//   k=2 时退化为 S_0 = W_2[p_0]、S_1 = W_2[p_0] ∪ W_2[p_1]，
//   与原版 kA/kB 等价（原版用更小的最小掩码，本版用 W_k 的保守掩码，
//   多排的位恰好是被对角线覆盖的位，不改变解集）。
//
// 内部剪枝：距离 ≤ k 的行，一律排除 W_k[列]（同样保守、不改变解集）。
//
// 编译: clang++ -O3 -std=c++17 -march=native -o nqp_range nqp_range.cpp
// 运行: RANGE=3 ./nqp_range <n> [线程数]
//        RANGE=1 走原键无交路径，RANGE=2/3 走块层 W_k 掩码
// ============================================================
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#include <thread>
#include <atomic>
#include <chrono>
#include <cstring>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__AVX2__)
#include <immintrin.h>
#endif
using namespace std;
typedef uint64_t u64;
typedef uint32_t u32;

static int N, M, FULLMASK, K = 2;
static u64 m1, m2;
static int lo1, lo2, S2, KEYBITS;
static int dcSuper, dcBlock;
static int MODE_CAS = 1, MODE_TRIE = 0, USE_SIMD = 1;
static u32 WK[5][32];                    // WK[j][c] = { c-j .. c+j } 内的列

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
    vector<Node>   pool;
    u64 cnt = 0, queries = 0, nk = 0, nodeMax = 0;
    u64 blk = 0, blkSkip = 0, scans = 0;
    u64 kSkip = 0;
    int gW = -1, gRowLo = 1 << 30;        // odd n：中心行 (M,w) 对上半的常量约束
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
    for (size_t sp = 0; sp < c.zsup.size(); sp++) {
        const ZSuper &S = c.zsup[sp];
        u32 nb = S.b1 - S.b0;
        if (S.com & auKey) { c.blk += nb; c.blkSkip += nb; continue; }
        if (K >= 2) {
            // 跨缝距离 d = i + j + off，off = n 为奇数时下半从 M+1 起
            // 约束 i + j <= K - off  ⇒  j <= K-off-i  ⇒  用 S_{K-off-i}
            int off = (N & 1) ? 1 : 0;
            int lim = K - off;
            int hit = 0;
            for (int i = 1; i <= lim; i++)
                if (U[i - 1] & S.s[K - off - i]) { hit = 1; break; }
            if (hit) { c.blk += nb; c.blkSkip += nb; ++c.kSkip; continue; }
        }
        for (u32 b = S.b0; b < S.b1; b++) {
            ++c.blk;
            if (c.zblk[b].com & auKey) { ++c.blkSkip; continue; }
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
    if (K >= 2) {
        avail &= ~(int)badMask(cp1, cp2, cp3);
        if (row >= c.gRowLo) avail &= ~(int)WK[K][c.gW];
    }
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
    c.keys.clear(); c.zblk.clear(); c.zsup.clear();
    if (MODE_TRIE) trieReset(c);
    dfsDown(c, M, 0, 0, 0, Lmask, 0, 0, -1, -1, -1);
    if (c.pool.size() > c.nodeMax) c.nodeMax = c.pool.size();
    c.cnt = 0;
    collectUp(c, 0, M, 0, 0, 0, (int)Smask, 0, 0, 0, 0, -1, -1, -1);
}

static void solveOdd(Ctx &c, int w, u64 Smask)
{
    u64 base1 = 1ull << (M - w + N - 1);
    u64 base2 = 1ull << (M + w);
    int Lmask = (int)(FULLMASK ^ Smask ^ (1ull << w));
    c.keys.clear(); c.zblk.clear(); c.zsup.clear();
    if (MODE_TRIE) trieReset(c);
    // 中心行 (M,w) 对上半行 M-1..M-k 的约束是任务常量
    c.gW = w;
    c.gRowLo = (K >= 2) ? (M - K) : (1 << 30);
    dfsDown(c, M + 1, (1 << w), (1 << w) << 1, (1 << w) >> 1, Lmask, 0, 0, w, -1, -1);
    if (c.pool.size() > c.nodeMax) c.nodeMax = c.pool.size();
    c.cnt = 0;
    collectUp(c, 0, M, 0, 0, 0, (int)Smask, 0, 0, base1, base2, -1, -1, -1);
    c.gW = -1; c.gRowLo = 1 << 30;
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
                    if (kR != k0) wt++;
                    if (kC != k0 && kC != kR) wt++;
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

static void solveTask(Task t, Ctx &c)
{
    if (t.w < 0) solveEven(c, t.Smask);
    else         solveOdd(c, t.w, t.Smask);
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
    if ((N & 1) == 0) { lo = M;     hi = 3 * M - 2; }
    else              { lo = M + 1; hi = 3 * M - 1; }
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
    atomic<u64> tQ(0), tK(0), tNM(0), tBlk(0), tSkip(0), tScan(0), tKS(0);
    vector<thread> pool;
    for (int t = 0; t < nthreads; t++) {
        pool.emplace_back([&, t]() {
            Ctx c;
            for (;;) {
                size_t i = next.fetch_add(1);
                if (i >= tasks.size()) break;
                solveTask(tasks[i], c);
                threadCnt[t] += c.cnt * (u64)tasks[i].wt;
            }
            tQ.fetch_add(c.queries); tK.fetch_add(c.nk);
            tBlk.fetch_add(c.blk); tSkip.fetch_add(c.blkSkip); tScan.fetch_add(c.scans);
            tKS.fetch_add(c.kSkip);
            if (c.nodeMax > tNM.load()) tNM.store(c.nodeMax);
        });
    }
    for (auto &th : pool) th.join();
    u64 total = 0;
    for (u64 v : threadCnt) total += v;

    auto t1 = chrono::steady_clock::now();
    double sec = chrono::duration<double>(t1 - t0).count();
    printf("RESULT n=%d k=%d count=%llu time=%.3f threads=%d tasks=%zu keys=%llu keysPerTask=%.1f blk=%llu skip=%llu kskip=%llu scans=%llu\n",
           N, K, (unsigned long long)total, sec, nthreads, tasks.size(),
           (unsigned long long)tK.load(),
           tasks.empty() ? 0.0 : (double)tK.load() / (double)tasks.size(),
           (unsigned long long)tBlk.load(), (unsigned long long)tSkip.load(),
           (unsigned long long)tKS.load(), (unsigned long long)tScan.load());
    return 0;
}
