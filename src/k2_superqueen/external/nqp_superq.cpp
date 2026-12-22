// ============================================================
// nqp_kopt.cpp —— 键合并 + 三种拼接策略对照（含 SIMD 向量化）
//
// 改动一（已验证）：删掉 down1/down2 与 ((a1&D1)|(a2&D2))==0。
//   键掩码区间 [M,3M-2] 恰等于上下半对角线可能相交的全部区间，
//   故"键位无交"与"对角线无冲突"等价；叶端只需存一个 8B 键。
//   （n=14/16 关掉精确判定后计数一字不差，见实验记录）
//
// 改动二：拼接策略可切换，用于对照
//   MODE=cas   三级前缀块 + 键表（原程序结构的键合并版）  [默认]
//   MODE=line  无块层级，全表线性扫描
//   MODE=trie  二进制前缀树子集计数查询
//   SIMD=0/1   叶扫描是否用 NEON/AVX 向量化（默认 1，仅对 cas/line 有效）
//
// 改动三：KNIGHT=1  —— 超皇后（amazon=后+马）计数
//   马步 |Δr|,|Δc| ∈ {(1,2),(2,1)}，跨切缝时只有 |Δr|≤2 的四行参与，
//   故跨缝约束=「上半 M-2、M-1 两行」对「下半 M、M+1 两行」，共三条：
//     (M-2,M):|Δc|=1   (M-1,M):|Δc|=2   (M-1,M+1):|Δc|=1
//   下半这两行恰在超块前缀内，故 p,q 在整个超块内唯一确定，
//   马步判定可整体上移到超块层，叶层与键预筛一字不改、且不漏判。
//   odd n 时中列皇后 (M,w) 的贡献是任务常量，在两侧分别作为固定掩码施加。
//
// 编译: clang++ -O3 -std=c++17 -o nqp_kopt nqp_kopt.cpp
// 运行: ./nqp_kopt <n> [线程数]      (4<=n<=24)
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

static int N, M, FULLMASK;
static u64 m1, m2;
static int lo1, lo2, S2, KEYBITS;
static int dcSuper, dcBlock;
static int MODE_CAS = 1, MODE_TRIE = 0, USE_SIMD = 1;
static int KNIGHT = 0;
static int T1T[32], T2T[32];            // 马步掩码表: T1T[c]=c±1, T2T[c]=c±2
static inline int KM1(int c) { return c < 0 ? 0 : T1T[c]; }
static inline int KM2(int c) { return c < 0 ? 0 : T2T[c]; }

static inline u64 rawKey(u64 a1, u64 a2)
{
    return (((a1 & m1) >> lo1) << S2) | ((a2 & m2) >> lo2);
}

struct ZBlock { u64 com; u32 beg, end; };            // 16B
struct ZSuper { u64 com; u32 b0, b1; u32 kA, kB; };  // 24B（kA,kB 仅 KNIGHT 用）
struct Node   { u32 ch[2]; u64 cnt; };               // 16B

struct Ctx {
    vector<u64>    keys;                 // 叶键(8B/叶)
    vector<ZBlock> zblk, dummy1;
    vector<ZSuper> zsup, dummy2;
    vector<Node>   pool;                 // trie
    u64 cnt = 0, queries = 0, nk = 0, nodeMax = 0;
    u64 blk = 0, blkSkip = 0, scans = 0;
    u64 kSkip = 0;                       // 超块被马步否掉的次数
    int gRowA = -1, gMaskA = 0, gRowB = -1, gMaskB = 0;  // odd n 的任务常量守卫
};

// ---------------- 叶扫描: 数 keys[i..n) 中与 auKey 位无交的个数 ----------------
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
    uint64x2_t a0 = vz, a1 = vz;                    // 向量内累加, 避免逐 lane 取值
    for (; t + 4 <= n; t += 4) {
        uint64x2_t v0 = vld1q_u64(kp + t);
        uint64x2_t v1 = vld1q_u64(kp + t + 2);
        a0 = vsubq_u64(a0, vceqq_u64(vandq_u64(v0, vm), vz));   // 命中时 -(-1) = +1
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

// ---------------- trie ----------------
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

// ---------------- 下半棋盘 ----------------
static void dfsDown(Ctx &c, int row, int colMask, int ld, int rd, int allowed,
                    u64 a1, u64 a2, int cp1, int cp2)
{
    if (MODE_CAS) {
        if (row == dcSuper) {
            u32 kA = 0, kB = 0;
            if (KNIGHT) {
                if ((N & 1) == 0) {              // p=行M(cp2), q=行M+1(cp1)
                    int p = cp2, q = cp1;
                    kA = (u32)T1T[p < 0 ? 0 : p];            // 上行M-2: |Δc|=1
                    kB = (u32)(KM2(p) | KM1(q));             // 上行M-1: |Δc|=2 与 |Δc|=1
                } else {                          // p=行M+1(cp2)
                    int p = cp2;
                    kA = 0;                                    // 上行M-2 与本行无跨缝关系
                    kB = (u32)KM1(p);                          // 上行M-1: |Δc|=1
                }
            }
            c.zsup.push_back({ rawKey(a1, a2), (u32)c.zblk.size(), 0, kA, kB });
            int avail = allowed & ~(colMask | ld | rd);
            if (KNIGHT) avail &= ~(KM2(cp1) | KM1(cp2));
            while (avail) {
                int bit = avail & (-avail); avail ^= bit;
                int col = __builtin_ctz(bit);
                dfsDown(c, row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1, allowed,
                        a1 | (1ull << (row - col + N - 1)), a2 | (1ull << (row + col)), col, cp1);
            }
            c.zsup.back().b1 = (u32)c.zblk.size();
            return;
        }
        if (row == dcBlock) {
            c.zblk.push_back({ rawKey(a1, a2), (u32)c.keys.size(), 0 });
            int avail = allowed & ~(colMask | ld | rd);
            if (KNIGHT) avail &= ~(KM2(cp1) | KM1(cp2));
            while (avail) {
                int bit = avail & (-avail); avail ^= bit;
                int col = __builtin_ctz(bit);
                dfsDown(c, row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1, allowed,
                        a1 | (1ull << (row - col + N - 1)), a2 | (1ull << (row + col)), col, cp1);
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
    if (KNIGHT) avail &= ~(KM2(cp1) | KM1(cp2));
    while (avail) {
        int bit = avail & (-avail); avail ^= bit;
        int col = __builtin_ctz(bit);
        dfsDown(c, row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1, allowed,
                a1 | (1ull << (row - col + N - 1)), a2 | (1ull << (row + col)), col, cp1);
    }
}

// ---------------- 拼接 ----------------
static inline u64 joinOne(Ctx &c, u64 a1, u64 a2, int ua, int ub)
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
        if (c.zsup[sp].com & auKey) {
            c.blk += c.zsup[sp].b1 - c.zsup[sp].b0;
            c.blkSkip += c.zsup[sp].b1 - c.zsup[sp].b0;
            continue;
        }
        if (KNIGHT && (((int)c.zsup[sp].kA & ua) | ((int)c.zsup[sp].kB & ub))) {
            c.blk += c.zsup[sp].b1 - c.zsup[sp].b0;
            c.blkSkip += c.zsup[sp].b1 - c.zsup[sp].b0;
            ++c.kSkip;
            continue;
        }
        for (u32 b = c.zsup[sp].b0; b < c.zsup[sp].b1; b++) {
            ++c.blk;
            if (c.zblk[b].com & auKey) { ++c.blkSkip; continue; }
            u32 e0 = c.zblk[b].end, b0 = c.zblk[b].beg;
            c.scans += e0 - b0;
            local += scanKeys(kp + b0, e0 - b0, auKey);
        }
    }
    return local;
}

// ---------------- 上下半枚举 ----------------
static void collectUp(Ctx &c, int row, int rowEnd, int colMask, int ld, int rd,
                      int allowed, u64 a1, u64 a2, u64 base1, u64 base2, int cp1, int cp2)
{
    if (row == rowEnd) {
        if ((a1 & base1) | (a2 & base2)) return;
        int ua = (cp2 >= 0) ? (1 << cp2) : 0;   // 行 M-2 的列
        int ub = (cp1 >= 0) ? (1 << cp1) : 0;   // 行 M-1 的列
        c.cnt += joinOne(c, a1, a2, ua, ub);
        return;
    }
    int avail = allowed & ~(colMask | ld | rd);
    if (KNIGHT) {
        avail &= ~(KM2(cp1) | KM1(cp2));
        if (row == c.gRowA) avail &= ~c.gMaskA;
        if (row == c.gRowB) avail &= ~c.gMaskB;
    }
    while (avail) {
        int bit = avail & (-avail); avail ^= bit;
        int col = __builtin_ctz(bit);
        collectUp(c, row + 1, rowEnd, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1, allowed,
                  a1 | (1ull << (row - col + N - 1)), a2 | (1ull << (row + col)), base1, base2, col, cp1);
    }
}

static void solveEven(Ctx &c, u64 Smask)
{
    int Lmask = (int)(FULLMASK ^ Smask);
    c.keys.clear(); c.zblk.clear(); c.zsup.clear();
    if (MODE_TRIE) trieReset(c);
    dfsDown(c, M, 0, 0, 0, Lmask, 0, 0, -1, -1);
    if (c.pool.size() > c.nodeMax) c.nodeMax = c.pool.size();
    c.cnt = 0;
    collectUp(c, 0, M, 0, 0, 0, (int)Smask, 0, 0, 0, 0, -1, -1);
}

static void solveOdd(Ctx &c, int w, u64 Smask)
{
    u64 base1 = 1ull << (M - w + N - 1);
    u64 base2 = 1ull << (M + w);
    int Lmask = (int)(FULLMASK ^ Smask ^ (1ull << w));
    c.keys.clear(); c.zblk.clear(); c.zsup.clear();
    if (MODE_TRIE) trieReset(c);
    c.gRowA = (KNIGHT && M >= 2) ? M - 2 : -1; c.gMaskA = KM1(w);
    c.gRowB = (KNIGHT && M >= 1) ? M - 1 : -1; c.gMaskB = KM2(w);
    dfsDown(c, M + 1, (1 << w), (1 << w) << 1, (1 << w) >> 1, Lmask, 0, 0, w, -1);
    if (c.pool.size() > c.nodeMax) c.nodeMax = c.pool.size();
    c.cnt = 0;
    collectUp(c, 0, M, 0, 0, 0, (int)Smask, 0, 0, base1, base2, -1, -1);
    c.gRowA = c.gRowB = -1;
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
    S2 = hi - lo + 1; KEYBITS = 2 * S2;

    const char *mode = getenv("MODE");
    if (mode && mode[0] == 'l') { MODE_CAS = 0; MODE_TRIE = 0; }
    else if (mode && mode[0] == 't') { MODE_CAS = 0; MODE_TRIE = 1; }
    if (getenv("SIMD") && atoi(getenv("SIMD")) == 0) USE_SIMD = 0;
    if (getenv("KNIGHT") && atoi(getenv("KNIGHT")) == 1) KNIGHT = 1;
    if (KNIGHT) { MODE_CAS = 1; MODE_TRIE = 0; }        // 马步判定挂在超块层
    for (int c = 0; c < N; c++) {
        T1T[c] = T2T[c] = 0;
        if (c - 1 >= 0) T1T[c] |= 1 << (c - 1);
        if (c + 1 <  N) T1T[c] |= 1 << (c + 1);
        if (c - 2 >= 0) T2T[c] |= 1 << (c - 2);
        if (c + 2 <  N) T2T[c] |= 1 << (c + 2);
    }

    int dStart = (N & 1) ? M + 1 : M;
    dcBlock = dStart + 3; dcSuper = dcBlock - 1;
    if (getenv("DCB")) dcBlock = atoi(getenv("DCB"));
    if (getenv("DCS")) dcSuper = atoi(getenv("DCS")); else dcSuper = dcBlock - 1;
    if (KNIGHT) { dcSuper = dStart + 2; dcBlock = dStart + 3; }  // 超块前缀须盖住切口两行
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
    const char *mname = MODE_TRIE ? "trie" : (MODE_CAS ? "cas" : "line");
    printf("RESULT n=%d count=%llu time=%.3f threads=%d tasks=%zu mode=%s simd=%d knight=%d queries=%llu keys=%llu keysPerTask=%.1f blk=%llu skip=%llu kskip=%llu scans=%llu nodeMax=%llu\n",
           N, (unsigned long long)total, sec, nthreads, tasks.size(), mname, USE_SIMD, KNIGHT,
           (unsigned long long)tQ.load(), (unsigned long long)tK.load(),
           tasks.empty() ? 0.0 : (double)tK.load() / (double)tasks.size(),
           (unsigned long long)tBlk.load(), (unsigned long long)tSkip.load(),
           (unsigned long long)tKS.load(),
           (unsigned long long)tScan.load(), (unsigned long long)tNM.load());
    return 0;
}
//（注：内容由AI生成）
