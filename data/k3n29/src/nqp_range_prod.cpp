// ============================================================
// nqp_range_prod.cpp —— range-k 皇后族统一计数 · 生产版
//
// 搜索内核（键构造 / 三级前缀块 / 叶层扫描 / NEON·AVX2 / G4 轨道约化）
// 与 nqp_range_ck.cpp 逐行一致，未改动任何判定逻辑。
// 外围新增：
//   1) task vector reserve（按组合数预估，避免大 n 时 2 倍复制峰值）
//   2) 分级统计：全部计数在任务级本地累加，每 CKFLUSH 个任务才落一次原子
//   3) checkpoint 校验边车 .idx：每块 (块号, XOR校验, 贡献和)，续算时逐块核对
//   4) 单实例锁 .lock：防止同一 ck 被两个进程同时写
//   5) verify 模式：只读 ck 独立重算，给最终三方对账用
//   6) [env]/[mark]/[prog] 三级日志，[mark] 是独立计数账本
//
// 编译(Linux):   g++ -O3 -std=c++17 -mavx2 -o t_prod nqp_range_prod.cpp
// 编译(Win):     见 Makefile 注释
// 运行:          RANGE=k ./t_prod <n> [线程数] [ck文件]
// 验证:          ./t_prod verify <ck文件>
// 环境变量:      RANGE DCB DCS SYM MODE SIMD CKFLUSH MARK TRACE STAT
//                CKBAK=<目录>  开启自动备份（默认关）；CKBAK_PCT=10 每 +10% 一份；
//                CKBAK_HOURS=24 每 24 小时一份；CKBAK_VERIFY=1 拷完再校验备份
//                CKBAK_KEEP=2  滚动保留最近几份（默认 2）；CKBAK=off 彻底关闭
//                默认对大算例（ntasks>=1e6）自动开启，目录 <ck>.bak
//                MAXSEC（到时优雅停止）  CLEAN（开跑前删 ck）  FORCE（无视锁）
//                CKRELAX（允许 n/k/ntasks 一致但 dcb/dcs 变化时续算）
// ============================================================
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstdarg>
#include <vector>
#include <string>
#include <thread>
#include <atomic>
#include <chrono>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <algorithm>
#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/statvfs.h>
#endif
#if defined(_WIN32)
#include <io.h>
#include <fcntl.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>
#endif
#include <process.h>
#else
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <signal.h>
#include <cerrno>
#endif

#if defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__AVX2__)
#include <immintrin.h>
#endif
using namespace std;
typedef uint64_t u64;

// ---- 64 位文件偏移（必须有） ----
// Windows 的 long 只有 32 位：文件超过 2 GB 时 ftell 溢出返回 -1，
// 后果是 records 被算成 0、runner 在尾部 verify 打假 OK-PARTIAL，
// 更糟的是续算时把"边车超长"误判成真并把 ck 截断成 64 字节。
static inline long long ftell64(FILE *f) {
#if defined(_WIN32)
    return _ftelli64(f);
#else
    return (long long)ftello(f);
#endif
}
static inline int fseek64(FILE *f, long long off, int whence) {
#if defined(_WIN32)
    return _fseeki64(f, off, whence);
#else
    return fseeko(f, (off_t)off, whence);
#endif
}
typedef uint32_t u32;

static int N, M, FULLMASK, K = 2;
static u64 m1, m2;
static int lo1, lo2, S2, KEYBITS;
static int dcSuper, dcBlock, gDStart = 0;
static int MODE_CAS = 1, MODE_TRIE = 0, USE_SIMD = 1;
static u32 WK[5][32];                    // WK[j][c] = { c-j .. c+j } 内的列
static const char *BUILD_TAG = "prod-2026-12-12-A";   // 本版新增可选自动备份 CKBAK*
static const char *nowStr();          // 前置声明（锁文件里要用）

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
    // ---- 原有计数 ----
    u64 cnt = 0, queries = 0, nk = 0, nodeMax = 0;
    u64 blk = 0, blkSkip = 0, scans = 0;
    u64 kSkip = 0;
    // ---- 新增计数（全部为累加量，不引入额外分支）----
    u64 nsuper = 0;    // 超块测试次数（每 query 记 zsup.size()，一次加）
    u64 dsup   = 0;    // 超块掩码命中次数
    u64 covD   = 0;    // 超块掩码命中时被"罩住"的块数（一次 AND 就计入 blk/skip）
    u64 covK   = 0;    // 跨缝命中时被罩住的块数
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
    if (cp1 >= 0) b |= WK[K][cp1];
    if (K >= 2 && cp2 >= 0) b |= WK[K][cp2];
    if (K >= 3 && cp3 >= 0) b |= WK[K][cp3];
    return b;
}

// ---------------- 下半枚举 ----------------
static void dfsDown(Ctx &c, int row, int colMask, int ld, int rd, int allowed,
                    u64 a1, u64 a2, int cp1, int cp2, int cp3,
                    int c0, int c1, int c2)
{
    if (MODE_CAS) {
        if (row == dcSuper) {
            ZSuper z;
            z.com = rawKey(a1, a2);
            z.b0 = (u32)c.zblk.size();
            z.b1 = 0;
            z.s[0] = z.s[1] = z.s[2] = 0;
            if (K >= 2) {
                // s[j] = ∪_{t<=j} W_k[p_t]，p_t 是下半第 t+1 行（行 dStart+t）的列。
                // 这里用独立传递的 c0/c1/c2，而不是"最近三行" cp1/cp2/cp3，
                // 因此 dcSuper 允许大于 dStart+K 而不丢 p_0。
                int P[3] = { c0, c1, c2 };
                u32 cum = 0;
                for (int j = 0; j < K; j++) {
                    int cc = (j < 3) ? P[j] : -1;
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
                        col, cp1, cp2,
                        (row == gDStart) ? col : c0,
                        (row == gDStart + 1) ? col : c1,
                        (row == gDStart + 2) ? col : c2);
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
                        col, cp1, cp2,
                        (row == gDStart) ? col : c0,
                        (row == gDStart + 1) ? col : c1,
                        (row == gDStart + 2) ? col : c2);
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
                col, cp1, cp2,
                (row == gDStart) ? col : c0,
                (row == gDStart + 1) ? col : c1,
                (row == gDStart + 2) ? col : c2);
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
    c.nsuper += (u64)c.zsup.size();          // 一次加，替代循环内自增
    for (size_t sp = 0; sp < c.zsup.size(); sp++) {
        const ZSuper &S = c.zsup[sp];
        u32 nb = S.b1 - S.b0;
        if (S.com & auKey) {
            c.blk += nb; c.blkSkip += nb; c.covD += nb; ++c.dsup; continue;
        }
        if (K >= 2) {
            int off = (N & 1) ? 1 : 0;
            int lim = K - off;
            int hit = 0;
            for (int i = 1; i <= lim; i++)
                if (U[i - 1] & S.s[K - off - i]) { hit = 1; break; }
            if (hit) {
                c.blk += nb; c.blkSkip += nb; c.covK += nb; ++c.kSkip; continue;
            }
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
    dfsDown(c, M, 0, 0, 0, Lmask, 0, 0, -1, -1, -1, -1, -1, -1);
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
    c.gW = w;
    c.gRowLo = (K >= 2) ? (M - K) : (1 << 30);
    dfsDown(c, M + 1, (1 << w), (1 << w) << 1, (1 << w) >> 1, Lmask, 0, 0, w, -1, -1, -1, -1, -1);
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

// 组合数（n≤30，不溢出 u64）
static u64 binom(int n, int r)
{
    if (r < 0 || r > n) return 0;
    if (r > n - r) r = n - r;
    u64 v = 1;
    for (int i = 1; i <= r; i++) v = v * (u64)(n - r + i) / (u64)i;
    return v;
}

// ======================= checkpoint =======================
// 主文件：64 字节头 + 16 字节记录（taskIdx, contribution）
//   头: magic(8) | n | k | ntasks | dcb | dcs | ckflush | reserved
// 边车 .idx：每 ckflush 条记录一块，导出 24 字节
//   (blockNo, XOR(记录), SUM(贡献))
// 恢复规则：
//   - 只信任被边车覆盖的整数块；尾部未覆盖的记录一律截断重算（安全侧）
//   - 逐块核对 XOR 与 SUM，任何不符即报错退出，不"猜"着继续
//   - 逐条检查 idx < ntasks 且不重复，重复即报错（否则会双计）
static const char CK_MAGIC[8] = {'N','Q','P','C','K','0','0','2'};
static const int  CK_HDR = 8;                 // 头长 = 8 个 u64 = 64 字节
static u64 gCkFlush = 8192;                   // 每块记录数，同时是 fsync 粒度

struct SpinLock {
    std::atomic_flag f = ATOMIC_FLAG_INIT;
    void lock()   { while (f.test_and_set(std::memory_order_acquire)) { } }
    void unlock() { f.clear(std::memory_order_release); }
};

// ---- 日志：屏幕 + 文件双写（LOG=<path> 环境变量）----
// 不依赖 PowerShell 管道，避免十天长跑里会话断开导致日志丢失
static FILE *gLog = nullptr;
static SpinLock gLogMu;
static int oLog(const char *fmt, ...)
{
    char buf[4096];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return n;
    gLogMu.lock();
    fputs(buf, stdout);
    if (gLog) { fputs(buf, gLog); fflush(gLog); }
    gLogMu.unlock();
    return n;
}
#define printf oLog

struct Ck {
    FILE *fp = nullptr;
    FILE *sf = nullptr;            // 边车
    SpinLock mu;
    std::vector<unsigned char> done;
    u64    base = 0;
    u64    baseRecs = 0;           // 续算时文件里已有的记录数（自动备份按它算完成度）
    size_t baseDone = 0;
    size_t written = 0;            // 本次会话写入记录数
    size_t ntasks = 0;
    u64    blkXor = 0, blkSum = 0; // 当前未完成的块
    u64    blocks = 0;             // 边车已有块数
};

static void wrHeader(FILE *f, u64 n, u64 k, u64 nt, u64 dcb, u64 dcs, u64 cfl)
{
    u64 h[CK_HDR];
    memset(h, 0, sizeof h);
    memcpy(h, CK_MAGIC, 8);
    h[1] = n; h[2] = k; h[3] = nt; h[4] = dcb; h[5] = dcs; h[6] = cfl;
    fwrite(h, 8, CK_HDR, f);
}

static bool rdHeader(FILE *f, u64 *h)
{
    if (fread(h, 8, CK_HDR, f) != (size_t)CK_HDR) return false;
    return memcmp(h, CK_MAGIC, 8) == 0;
}

// ---- 累计运行时长（跨进程，存在 ck 头第 8 个 u64 里，旧文件此位为 0）----
static const auto gProcStart = std::chrono::steady_clock::now();
static unsigned long long gPrevRunMs = 0;
static FILE *gHdrFp = nullptr;
static unsigned long long procElapsedMs(void)
{
    return (unsigned long long)std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now() - gProcStart).count();
}
static void hdrOpen(const char *path)
{
    if (gHdrFp) { fclose(gHdrFp); gHdrFp = nullptr; }
    gHdrFp = fopen(path, "r+b");
}
// 只更新头里的累计时长，不 fsync：这是统计量，丢了不影响正确性
static void hdrTouch(void)
{
    if (!gHdrFp) return;
    u64 ms = gPrevRunMs + procElapsedMs();
    fseek64(gHdrFp, 7 * 8, SEEK_SET);
    fwrite(&ms, 8, 1, gHdrFp);
    fflush(gHdrFp);
}

static std::atomic<unsigned long long> gFsyncCnt{0}, gFsyncNs{0};
static void refresh(FILE *f)
{
    auto t0 = std::chrono::steady_clock::now();
#if defined(_WIN32)
    _commit(_fileno(f));
#else
    fsync(fileno(f));
#endif
    auto t1 = std::chrono::steady_clock::now();
    gFsyncCnt.fetch_add(1, std::memory_order_relaxed);
    gFsyncNs.fetch_add((unsigned long long)std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count(),
                       std::memory_order_relaxed);
}


// ---------------- 自动备份（默认关闭；与原有 ck 完全解耦） -------------------
//   CKBAK=<目录>      开启；建议指向另一块物理盘或另一台机器（同盘备份只防误删）
//   CKBAK_PCT=10      完成度每增加这么多百分点触发一次（默认 10）
//   CKBAK_HOURS=24    距上次备份超过这么多小时也触发（默认 24；0=关掉时间触发）
//   CKBAK_VERIFY=1    拷贝完对备份再跑一遍 doVerify（慢，默认关）
// 只会在"整块记录与其边车都已 fsync 完成"的瞬间取数，拷贝的是已登记前缀，
// 因此运行中做的备份也一定是自洽的一对。
static std::string gBakDir, gCkPath;
static int  gBakPct = 10, gBakHours = 24, gBakVerifyFlag = 0, gBakKeep = 2;
static double gBakNextPct = 100.0;
static std::chrono::steady_clock::time_point gBakLastT = std::chrono::steady_clock::now();

static int doVerify(const char *path);   // 前置声明

// ---- 备份目录管理：剩余空间、列旧份、滚动修剪 ----
static bool freeBytesAt(const std::string &dir, u64 &out)
{
#if defined(_WIN32)
    ULARGE_INTEGER freeB;
    if (!GetDiskFreeSpaceExA(dir.c_str(), &freeB, nullptr, nullptr)) return false;
    out = (u64)freeB.QuadPart;
    return true;
#else
    struct statvfs s;
    if (statvfs(dir.c_str(), &s) != 0) return false;
    out = (u64)s.f_bavail * (u64)s.f_frsize;
    return true;
#endif
}

// 列出备份主文件（*.dat，不含 .idx），按最后修改时间升序（最旧在前）
static void listBaks(std::vector<std::string> &v)
{
    namespace fs = std::filesystem;
    v.clear();
    if (gBakDir.empty()) return;
    std::error_code ec;
    if (!fs::is_directory(gBakDir, ec)) return;
    std::vector<std::pair<fs::file_time_type, std::string>> t;
    for (auto &e : fs::directory_iterator(gBakDir, ec)) {
        if (ec) break;
        const std::string nm = e.path().filename().string();
        if (nm.size() > 4 && nm.compare(nm.size() - 4, 4, ".dat") == 0)
            t.emplace_back(fs::last_write_time(e.path(), ec), e.path().string());
    }
    std::sort(t.begin(), t.end(), [](const std::pair<fs::file_time_type, std::string> &a,
                                     const std::pair<fs::file_time_type, std::string> &b) {
        return a.first < b.first;
    });
    for (auto &x : t) v.push_back(x.second);
}

// 删掉最旧的一份（.dat 与 .idx 成对删）
static bool dropOldest()
{
    std::vector<std::string> v;
    listBaks(v);
    if (v.empty()) return false;
    std::remove(v[0].c_str());
    std::remove((v[0] + ".idx").c_str());
    oLog("[bak] prune %s\n", v[0].c_str());
    return true;
}

// 拷完自检通过后：只留最近 gBakKeep 份
static void pruneBaks()
{
    if (gBakKeep < 1) return;
    std::vector<std::string> v;
    listBaks(v);
    while ((int)v.size() > gBakKeep) {
        oLog("[bak] prune %s\n", v.front().c_str());
        std::remove(v.front().c_str());
        std::remove((v.front() + ".idx").c_str());
        v.erase(v.begin());
    }
}

static bool copyPrefix(const std::string &src, const std::string &dst, u64 nbytes)
{
    FILE *fi = fopen(src.c_str(), "rb");
    if (!fi) return false;
    FILE *fo = fopen(dst.c_str(), "wb");
    if (!fo) { fclose(fi); return false; }
    std::vector<unsigned char> buf(1u << 20);
    u64 left = nbytes;
    bool ok = true;
    while (left) {
        size_t want = (size_t)(left < (u64)buf.size() ? left : (u64)buf.size());
        size_t got = fread(buf.data(), 1, want, fi);
        if (!got) { ok = false; break; }
        if (fwrite(buf.data(), 1, got, fo) != got) { ok = false; break; }
        left -= got;
    }
    fflush(fo); refresh(fo);
    fclose(fo); fclose(fi);
    return ok && left == 0;
}

static void doBak(u64 recs, u64 blocks, double pct)
{
    static int sepW = -1;
    if (sepW < 0) {
#if defined(_WIN32)
        sepW = '\\';
#else
        sepW = '/';
#endif
    }
    auto t0 = std::chrono::steady_clock::now();
    time_t tt = time(nullptr);
    struct tm tmv;
#if defined(_WIN32)
    localtime_s(&tmv, &tt);
#else
    localtime_r(&tt, &tmv);
#endif
    char stamp[32];
    strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", &tmv);
    char base[640];
    static int bakSeq = 0;
    snprintf(base, sizeof base, "%s%cck_n%d_k%d_p%03d_%s_s%02d",
             gBakDir.c_str(), sepW, N, K, (int)(pct * 10.0 + 0.5), stamp, ++bakSeq);
    std::string sDat = gCkPath, sIdx = gCkPath + ".idx";
    std::string dDat = std::string(base) + ".dat", dIdx = std::string(base) + ".dat.idx";
    u64 nbDat = (u64)CK_HDR * 8 + recs * 16, nbIdx = blocks * 24;
    // 同盘备份：先确认空间够（不够就按滚动规则删最旧的那份），避免拷到一半把盘写满
    u64 need = nbDat + nbIdx + (64ull << 20), avail = 0;
    if (freeBytesAt(gBakDir, avail)) {
        while (avail < need) {
            if (!dropOldest()) break;
            if (!freeBytesAt(gBakDir, avail)) break;
        }
        if (avail < need) {
            oLog("[bak] SKIP pct=%.2f%% need=%.0fMB free=%.0fMB\n",
                 pct, (double)need / 1048576.0, (double)avail / 1048576.0);
            return;
        }
    }
    bool ok = copyPrefix(sDat, dDat, nbDat) && copyPrefix(sIdx, dIdx, nbIdx);
    u64 s1 = 0, s2 = 0;
    { FILE *f = fopen(dDat.c_str(), "rb"); if (f) { fseek64(f, 0, SEEK_END); long long v = ftell64(f); s1 = (v > 0) ? (u64)v : 0; fclose(f); } }
    { FILE *f = fopen(dIdx.c_str(), "rb"); if (f) { fseek64(f, 0, SEEK_END); long long v = ftell64(f); s2 = (v > 0) ? (u64)v : 0; fclose(f); } }
    auto t1 = std::chrono::steady_clock::now();
    double sec = std::chrono::duration<double>(t1 - t0).count();
    oLog("[bak] pct=%.2f%% recs=%llu blocks=%llu -> %s%s (%.1fMB+%.0fKB) %s t=%.1fs\n",
         pct, (unsigned long long)recs, (unsigned long long)blocks, base,
         ok ? "" : "  <-- COPY FAILED",
         (double)s1 / 1048576.0, (double)s2 / 1024.0,
         (s1 == nbDat && s2 == nbIdx) ? "SIZE-OK" : "SIZE-BAD", sec);
    if (s1 == nbDat && s2 == nbIdx) pruneBaks();            // 只留最近 gBakKeep 份
    else { std::remove(dDat.c_str()); std::remove(dIdx.c_str()); }

    if (gBakVerifyFlag && s1 == nbDat) {
        int rc = doVerify(dDat.c_str());
        oLog("[bak] verify(%s) rc=%d\n", dDat.c_str(), rc);
    }
}

// 在锁内判：该不该备份，并把"已登记前缀"的口径取好（本函数只算不拷）
static bool bakShould(Ck &ck, u64 &recs, u64 &blocks, double &pct)
{
    if (gBakDir.empty()) return false;
    recs = ck.baseRecs + (u64)ck.written;
    blocks = ck.blocks;
    u64 covered = blocks * gCkFlush;
    if (covered < recs) recs = covered;          // 只拷"已登记块"覆盖的那部分
    pct = ck.ntasks ? 100.0 * (double)recs / (double)ck.ntasks : 0.0;
    auto now = std::chrono::steady_clock::now();
    double hrs = std::chrono::duration<double>(now - gBakLastT).count() / 3600.0;
    bool fire = (pct >= gBakNextPct) || (gBakHours > 0 && hrs >= (double)gBakHours);
    if (!fire) return false;
    while (gBakNextPct <= pct) gBakNextPct += (double)(gBakPct > 0 ? gBakPct : 10);
    gBakLastT = now;
    return true;
}

static inline void ckPut(Ck &ck, u64 idx, u64 contrib)
{
    bool bakOn = false; u64 bakRecs = 0, bakBlocks = 0; double bakPct = 0.0;
    ck.mu.lock();
    u64 rec[2] = { idx, contrib };
    fwrite(rec, 8, 2, ck.fp);
    ck.blkXor ^= idx;
    ck.blkSum += contrib;
    if ((++ck.written % gCkFlush) == 0) {
        fflush(ck.fp);
        refresh(ck.fp);                 // 1) 数据落盘
        u64 se[3] = { ck.blocks | ((u64)gCkFlush << 32), ck.blkXor, ck.blkSum };
        fwrite(se, 8, 3, ck.sf);        // 2) 再写边车
        fflush(ck.sf);
        refresh(ck.sf);                 // 3) 边车落盘
        hdrTouch();                     // 4) 顺手把累计运行时长记进头
        ck.blocks++;
        ck.blkXor = 0; ck.blkSum = 0;
        bakOn = bakShould(ck, bakRecs, bakBlocks, bakPct);
    }
    ck.mu.unlock();
    if (bakOn) doBak(bakRecs, bakBlocks, bakPct);   // 不持锁，最长一次拷 2.5GB
}

static inline void ckClose(Ck &ck)
{
    if (ck.fp) {
        hdrTouch();
        fflush(ck.fp); refresh(ck.fp);
        u64 todo = ck.written % gCkFlush;
        if (todo && ck.sf) {
            // 正常收尾：登记最后这个不满的块，保证 ck 文件 100% 被校验边车覆盖，
            // 下次 verify 才能报 COMPLETE，续算也不用重算尾部。
            u64 se[3] = { ck.blocks | (todo << 32), ck.blkXor, ck.blkSum };
            fwrite(se, 8, 3, ck.sf);
            fflush(ck.sf); refresh(ck.sf);
            ck.blocks++;
        }
        // 收尾再留一份 100% 的备份（此时最后一个不满块也已登记，覆盖完整）
        if (!gBakDir.empty() && ck.sf) {
            u64 recs = ck.baseRecs + (u64)ck.written;
            u64 covered = ck.blocks * gCkFlush;
            if (covered < recs) recs = covered;
            double pct = ck.ntasks ? 100.0 * (double)recs / (double)ck.ntasks : 0.0;
            doBak(recs, ck.blocks, pct);
        }
        if (ck.sf) { fclose(ck.sf); ck.sf = nullptr; }
        if (gHdrFp) { hdrTouch(); fclose(gHdrFp); gHdrFp = nullptr; }
        fclose(ck.fp); ck.fp = nullptr;
    }
}

static bool gResumed = false;

// 恢复：返回 0 正常（新建或续算），非 0 表示出错已退出
static void ckOpen(Ck &ck, const char *path, u64 n, u64 k, u64 nt, u64 dcb, u64 dcs, int relax)
{
    ck.ntasks = (size_t)nt;
    gCkPath.assign(path);
    ck.done.assign((size_t)((nt + 7) / 8), 0);
    std::string sp = std::string(path) + ".idx";

    FILE *f = fopen(path, "rb");
    u64 h[CK_HDR];
    bool have = false;
    if (f) { have = rdHeader(f, h); fclose(f); }

    if (have) {
        if (h[1] != n || h[2] != k || h[3] != nt) {
            oLog("[ck] FATAL header mismatch (n/k/ntasks %llu/%llu/%llu in file vs %llu/%llu/%llu requested).\n",
                    (unsigned long long)h[1], (unsigned long long)h[2], (unsigned long long)h[3],
                    (unsigned long long)n, (unsigned long long)k, (unsigned long long)nt);
            oLog("[ck] refusing: a typo in n or RANGE must never wipe a checkpoint.\n"
                            "[ck] delete the ck yourself, or set CKRELAX=1 to rebuild it.\n");
            if (!relax) exit(4);
            oLog("[ck] CKRELAX=1 -> rebuilding\n");
            have = false;
        } else if (h[4] != dcb || h[5] != dcs) {
            if (!relax) {
                oLog("[ck] dcb/dcs changed (%llu/%llu vs %llu/%llu).\n"
                                "[ck] per-task contribution is independent of block layout, but refusing by default for safety;\n"
                                "[ck] set CKRELAX=1 to resume with the new parameters.\n",
                        (unsigned long long)h[4], (unsigned long long)h[5],
                        (unsigned long long)dcb, (unsigned long long)dcs);
                exit(4);
            }
            oLog("[ck] WARN dcb/dcs changed (%llu/%llu -> %llu/%llu), continuing (CKRELAX=1)\n",
                    (unsigned long long)h[4], (unsigned long long)h[5],
                    (unsigned long long)dcb, (unsigned long long)dcs);
        }
    }
    if (have && h[6] != gCkFlush) {
        oLog("[ck] ckflush mismatch (%llu vs %llu) -> rebuild (different block boundaries would misalign the sidecar)\n",
                (unsigned long long)h[6], (unsigned long long)gCkFlush);
        have = false;
    }

    if (have) {
        FILE *sf = fopen(sp.c_str(), "rb");
        if (!sf) {
            oLog("[ck] sidecar %s missing, cannot verify ck integrity.\n"
                            "[ck] delete the ck and rerun, or set CKRELAX=1 to resume without verification (sidecar will be rebuilt).\n", sp.c_str());
            if (!relax) exit(5);
            f = fopen(path, "rb");
            if (!f) { oLog("[ck] cannot read %s\n", path); exit(2); }
            fseek64(f, 0, SEEK_END);
            long long fsz0 = ftell64(f);
            size_t m = (fsz0 > (long long)(CK_HDR*8)) ? (size_t)((fsz0 - (long long)(CK_HDR*8)) / 16) : 0;
            size_t mKeep = (m / (size_t)gCkFlush) * (size_t)gCkFlush;
            if (mKeep < m)
                oLog("[ck] discard %zu trailing records of an incomplete block (will be recomputed)\n", m - mKeep);
            fseek64(f, (long long)(CK_HDR*8), SEEK_SET);
            FILE *sfn = fopen(sp.c_str(), "wb");
            if (!sfn) { oLog("[ck] cannot create %s\n", sp.c_str()); exit(2); }
            std::vector<u64> buf(gCkFlush * 2);
            size_t blk = 0;
            for (size_t off = 0; off + gCkFlush <= mKeep; off += gCkFlush) {
                size_t got = fread(buf.data(), 8, gCkFlush * 2, f);
                if (got != gCkFlush * 2) { oLog("[ck] read failed off=%zu\n", off); exit(5); }
                u64 xr = 0, sm = 0;
                for (size_t i = 0; i < gCkFlush; i++) {
                    u64 idx = buf[2*i], c = buf[2*i+1];
                    xr ^= idx; sm += c;
                    if (idx >= nt) { oLog("[ck] record out of range idx=%llu\n", (unsigned long long)idx); exit(5); }
                    size_t p = (size_t)(idx >> 3); unsigned char bm = (unsigned char)(1u << (idx & 7));
                    if (ck.done[p] & bm) { oLog("[ck] duplicate record idx=%llu\n", (unsigned long long)idx); exit(6); }
                    ck.done[p] |= bm; ck.base += c;
                }
                u64 se[3] = { blk, xr, sm }; blk++;
                fwrite(se, 8, 3, sfn);
            }
            fflush(sfn); refresh(sfn); fclose(sfn);
            fclose(f);
            for (size_t i = 0; i < ck.ntasks; i++) if (ck.done[i >> 3] & (1u << (i & 7))) ++ck.baseDone;
            FILE *ft = fopen(path, "r+b");
            if (!ft) { oLog("[ck] cannot truncate %s\n", path); exit(2); }
            long keep = (long)(CK_HDR*8) + (long)(mKeep * 16);
#if defined(_WIN32)
            _chsize_s(_fileno(ft), keep);
#else
            if (ftruncate(fileno(ft), (off_t)keep) != 0) { oLog("[ck] truncate failed\n"); exit(2); }
#endif
            fclose(ft);
            ck.fp = fopen(path, "ab");
            ck.sf = fopen(sp.c_str(), "ab");
            if (!ck.fp || !ck.sf) { oLog("[ck] cannot append\n"); exit(2); }
            ck.blocks = (u64)blk; ck.written = 0; ck.baseRecs = (u64)mKeep;
            gPrevRunMs = h[7];
            hdrOpen(path);
            gResumed = true;
            oLog("[ck] resume(no-sidecar, rebuilt) %s : %zu/%zu done, base=%llu, blocks=%zu\n",
                    path, ck.baseDone, ck.ntasks, (unsigned long long)ck.base, blk);
            return;
        }

        // ---- 有边车：按登记条数逐块校验 ----
        // 边车条目：no = blockIndex(低32) | count(高32)，xr = XOR(记录)，sm = SUM(贡献)
        // 允许最后一块不满（正常收尾时会登记），其余必须满块
        struct Ent { u64 idx, cnt, xr, sm; };
        std::vector<Ent> ents;
        {
            u64 e[3];
            while (fread(e, 8, 3, sf) == 3)
                ents.push_back({ e[0] & 0xFFFFFFFFull, e[0] >> 32, e[1], e[2] });
            fclose(sf); sf = nullptr;
        }
        for (auto &e : ents) if (e.cnt == 0) e.cnt = gCkFlush;   // 兼容整块旧格式

        f = fopen(path, "rb");
        if (!f) { oLog("[ck] cannot read %s\n", path); exit(2); }
        fseek64(f, 0, SEEK_END);
        long long fsz = ftell64(f);
        size_t mAll = (fsz > (long long)(CK_HDR*8)) ? (size_t)((fsz - (long long)(CK_HDR*8)) / 16) : 0;
        if ((long long)(CK_HDR*8) + (long long)mAll * 16 != fsz)
            oLog("[ck] trailing partial bytes (%lld), will be truncated\n",
                    fsz - (long long)(CK_HDR*8) - (long long)mAll*16);

        fseek64(f, (long long)(CK_HDR*8), SEEK_SET);
        std::vector<u64> buf(gCkFlush * 2);
        size_t verified = 0, nGood = 0;
        for (size_t ei = 0; ei < ents.size(); ei++) {
            Ent &e = ents[ei];
            if (e.idx != (u64)ei) {
                oLog("[ck] sidecar block index mismatch ei=%zu idx=%llu -> refuse\n", ei, (unsigned long long)e.idx);
                exit(5);
            }
            if (e.cnt > gCkFlush) {
                oLog("[ck] illegal block count %llu -> refuse\n", (unsigned long long)e.cnt);
                exit(5);
            }
            if (verified + (size_t)e.cnt > mAll) {
                oLog("[ck] sidecar length exceeds file (block=%zu), treating as truncated\n", ei);
                break;
            }
            size_t got = fread(buf.data(), 8, (size_t)e.cnt * 2, f);
            if (got != (size_t)e.cnt * 2) {
                oLog("[ck] read failed block=%zu\n", ei); exit(5);
            }
            u64 xr = 0, sm = 0;
            for (size_t i = 0; i < (size_t)e.cnt; i++) {
                u64 idx = buf[2*i], c = buf[2*i+1];
                xr ^= idx; sm += c;
                if (idx >= nt) {
                    oLog("[ck] block=%zu record out of range idx=%llu\n", ei, (unsigned long long)idx);
                    exit(5);
                }
                size_t p = (size_t)(idx >> 3); unsigned char bm = (unsigned char)(1u << (idx & 7));
                if (ck.done[p] & bm) {
                    oLog("[ck] duplicate record idx=%llu (block=%zu)\n", (unsigned long long)idx, ei);
                    exit(6);
                }
                ck.done[p] |= bm; ck.base += c;
            }
            if (e.xr != xr || e.sm != sm) {
                oLog("[ck] checksum FAILED block=%zu xor=%llu/%llu sum=%llu/%llu\n",
                        ei, (unsigned long long)e.xr, (unsigned long long)xr,
                        (unsigned long long)e.sm, (unsigned long long)sm);
                exit(5);
            }
            verified += (size_t)e.cnt; nGood = ei + 1;
        }
        if (mAll > verified)
            oLog("[ck] discard %zu unregistered records (will be recomputed)\n", mAll - verified);
        fclose(f);

        for (size_t i = 0; i < ck.ntasks; i++) if (ck.done[i >> 3] & (1u << (i & 7))) ++ck.baseDone;

        FILE *ft = fopen(path, "r+b");
        if (!ft) { oLog("[ck] cannot truncate %s\n", path); exit(2); }
        long long keep = (long long)(CK_HDR*8) + (long long)verified * 16;
#if defined(_WIN32)
        _chsize_s(_fileno(ft), keep);
#else
        if (ftruncate(fileno(ft), (off_t)keep) != 0) { oLog("[ck] truncate failed\n"); exit(2); }
#endif
        fclose(ft);
        FILE *st = fopen(sp.c_str(), "r+b");
        if (st) {
#if defined(_WIN32)
            _chsize_s(_fileno(st), (long long)nGood * 24);
#else
            if (ftruncate(fileno(st), (off_t)nGood * 24) != 0) { oLog("[ck] sidecar truncate failed\n"); exit(2); }
#endif
            fclose(st);
        }

        ck.fp = fopen(path, "ab");
        ck.sf = fopen(sp.c_str(), "ab");
        if (!ck.fp || !ck.sf) { oLog("[ck] cannot append\n"); exit(2); }
        ck.blocks = (u64)nGood; ck.written = 0; ck.baseRecs = (u64)verified;
        gPrevRunMs = h[7];
        hdrOpen(path);
        gResumed = true;
        oLog("[ck] resume %s : %zu/%zu done, base=%llu, blocks=%zu, verified=%zu\n",
                path, ck.baseDone, ck.ntasks, (unsigned long long)ck.base, nGood, verified);
        return;
    }

    // 新建
    f = fopen(path, "wb");
    if (!f) { oLog("[ck] cannot create %s\n", path); exit(2); }
    wrHeader(f, n, k, nt, dcb, dcs, gCkFlush);
    fclose(f);
    f = fopen(sp.c_str(), "wb");
    if (!f) { oLog("[ck] cannot create %s\n", sp.c_str()); exit(2); }
    fclose(f);
    ck.fp = fopen(path, "ab");
    ck.sf = fopen(sp.c_str(), "ab");
    if (!ck.fp || !ck.sf) { oLog("[ck] cannot append\n"); exit(2); }
    ck.blocks = 0; ck.written = 0; ck.baseRecs = 0;
    gPrevRunMs = 0;
    hdrOpen(path);
    oLog("[ck] new %s : tasks=%llu ckflush=%llu\n",
            path, (unsigned long long)nt, (unsigned long long)gCkFlush);
}

// ---------------- 单实例锁 ----------------
static int gLockFd = -1;
static std::string gLockPath;

// 进程是否还活着（用于判定遗留锁是否安全接管）
static bool pidAlive(long pid)
{
    if (pid <= 0) return false;
#if defined(_WIN32)
    char cmd[192];
    snprintf(cmd, sizeof cmd, "tasklist /FI \"PID eq %ld\" /NH", pid);
    FILE *p = _popen(cmd, "r");
    if (!p) return true;                       // 查不到就当活着，宁可不接管
    char buf[512]; bool found = false;
    while (fgets(buf, sizeof buf, p)) if (strstr(buf, "nqp_range")) found = true;
    _pclose(p);
    return found;
#else
    errno = 0;
    int r = kill((pid_t)pid, 0);
    return !(r != 0 && errno == ESRCH);
#endif
}

static long lockPid(const char *p)
{
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    char buf[256];
    long pid = -1;
    if (fgets(buf, sizeof buf, f) && sscanf(buf, "pid=%ld", &pid) != 1) pid = -1;
    fclose(f);
    return pid;
}

// 正常退出（含 exit(4)/exit(5) 这类主动拒绝）也把锁清掉；
// 只有被强杀/断电才会留下 .lock，这时才需要 FORCE=1。
static void lockReleaseAtExit()
{
    if (gLockFd >= 0) {
#if defined(_WIN32)
        _close(gLockFd);
#else
        close(gLockFd);
#endif
        gLockFd = -1;
        remove(gLockPath.c_str());
    }
}

static bool lockAcquire(const char *ckpath, bool force)
{
    gLockPath = std::string(ckpath) + ".lock";
#if defined(_WIN32)
    if (force) _unlink(gLockPath.c_str());
    int fd = _open(gLockPath.c_str(), _O_CREAT | _O_EXCL | _O_WRONLY, _S_IREAD | _S_IWRITE);
#else
    if (force) unlink(gLockPath.c_str());
    int fd = open(gLockPath.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0644);
#endif
    if (fd < 0) {
        long pid = lockPid(gLockPath.c_str());
        bool alive = pidAlive(pid);
        if (!alive) {
            oLog("[lock] stale lock taken over (pid=%ld is not running)\n", pid);
#if defined(_WIN32)
            _unlink(gLockPath.c_str());
            fd = _open(gLockPath.c_str(), _O_CREAT | _O_EXCL | _O_WRONLY, _S_IREAD | _S_IWRITE);
#else
            unlink(gLockPath.c_str());
            fd = open(gLockPath.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0644);
#endif
        }
        if (fd < 0) {
            oLog("[lock] already held by a live process: %s\n", gLockPath.c_str());
            FILE *f = fopen(gLockPath.c_str(), "rb");
            if (f) {
                char line[256];
                while (fgets(line, sizeof line, f)) oLog("[lock]   %s", line);
                fclose(f);
            }
            oLog("[lock] if it is definitely dead, restart with FORCE=1.\n");
            return false;
        }
    }
    char buf[1024];
#if defined(_WIN32)
    const char *host = getenv("COMPUTERNAME"); if (!host) host = "?";
    snprintf(buf, sizeof buf, "pid=%d host=%s build=%s ck=%s started=%s\n",
             (int)_getpid(), host, BUILD_TAG, ckpath, nowStr());
#else
    char host[128] = "?";
    gethostname(host, sizeof host);
    snprintf(buf, sizeof buf, "pid=%d host=%s build=%s ck=%s started=%s\n",
             (int)getpid(), host, BUILD_TAG, ckpath, nowStr());
#endif
    size_t len = strlen(buf);
#if defined(_WIN32)
    _write(fd, buf, (unsigned)len);
#else
    ssize_t wr = write(fd, buf, len); (void)wr;
#endif
    gLockFd = fd;
    atexit(lockReleaseAtExit);
    return true;
}

// ---------------- 时间 ----------------
static const char *nowStr()
{
    static char b[64];
    time_t t = time(nullptr);
    struct tm lt;
#if defined(_WIN32)
    localtime_s(&lt, &t);
#else
    localtime_r(&t, &lt);
#endif
    strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", &lt);
    return b;
}

// ---------------- verify 模式 ----------------
static int doVerify(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { printf("VERIFY result=FAIL reason=open\n"); return 2; }
    u64 h[CK_HDR];
    if (!rdHeader(f, h)) { printf("VERIFY result=FAIL reason=header\n"); fclose(f); return 2; }
    printf("VERIFY file=%s n=%llu k=%llu ntasks=%llu dcb=%llu dcs=%llu ckflush=%llu\n",
           path, (unsigned long long)h[1], (unsigned long long)h[2], (unsigned long long)h[3],
           (unsigned long long)h[4], (unsigned long long)h[5], (unsigned long long)h[6]);
    fclose(f);
    u64 nt = h[3], cfl = h[6];

    std::string sp = std::string(path) + ".idx";
    FILE *sf = fopen(sp.c_str(), "rb");
    if (!sf) { printf("VERIFY result=FAIL reason=no-sidecar\n"); return 2; }
    std::vector<u64> tri;      // (blockIndex|count, xor, sum)
    { u64 e[3]; while (fread(e, 8, 3, sf) == 3) { tri.push_back(e[0]); tri.push_back(e[1]); tri.push_back(e[2]); } }
    fclose(sf);
    size_t nb = tri.size() / 3;

    f = fopen(path, "rb");
    fseek64(f, 0, SEEK_END);
    long long fsz = ftell64(f);
    size_t mAll = (fsz > (long long)(CK_HDR*8)) ? (size_t)((fsz - (long long)(CK_HDR*8)) / 16) : 0;

    std::vector<unsigned char> seen((size_t)((nt + 7) / 8), 0);
    fseek64(f, (long long)(CK_HDR*8), SEEK_SET);
    std::vector<u64> buf((size_t)cfl * 2);
    u64 total = 0; size_t verified = 0; size_t dup = 0; size_t oor = 0; size_t badBlk = 0;
    for (size_t ei = 0; ei < nb; ei++) {
        u64 cnt = tri[ei*3] >> 32;
        u64 bidx = tri[ei*3] & 0xFFFFFFFFull;
        if (cnt == 0) cnt = cfl;
        if (bidx != (u64)ei || cnt > cfl) { ++badBlk; continue; }
        if (verified + (size_t)cnt > mAll) break;
        size_t got = fread(buf.data(), 8, (size_t)cnt * 2, f);
        if (got != (size_t)cnt * 2) { printf("VERIFY result=FAIL reason=short-read block=%zu\n", ei); fclose(f); return 3; }
        u64 xr = 0, sm = 0;
        for (size_t i = 0; i < (size_t)cnt; i++) {
            u64 idx = buf[2*i], c = buf[2*i+1];
            xr ^= idx; sm += c;
            if (idx >= nt) { ++oor; continue; }
            size_t p = (size_t)(idx >> 3); unsigned char bm = (unsigned char)(1u << (idx & 7));
            if (seen[p] & bm) ++dup; else seen[p] |= bm;
        }
        if (tri[ei*3+1] != xr || tri[ei*3+2] != sm) {
            printf("VERIFY result=FAIL reason=checksum block=%zu xor=%llu/%llu sum=%llu/%llu\n",
                   ei, (unsigned long long)tri[ei*3+1], (unsigned long long)xr,
                   (unsigned long long)tri[ei*3+2], (unsigned long long)sm);
            fclose(f); return 3;
        }
        total += sm;
        verified += (size_t)cnt;
    }
    fclose(f);
    size_t done = 0;
    for (size_t i = 0; i < nt; i++) if (seen[i >> 3] & (1u << (i & 7))) ++done;
    printf("VERIFY records=%zu trusted=%zu blocks=%zu done=%zu dup=%zu oor=%zu badblk=%zu sum=%llu unverified=%zu\n",
           mAll, verified, nb, done, dup, oor, badBlk, (unsigned long long)total,
           mAll > verified ? mAll - verified : 0);
    if (dup || oor || badBlk) { printf("VERIFY result=FAIL reason=dup-oor-or-badblk\n"); return 4; }
    printf("VERIFY result=%s\n", done == (size_t)nt ? "OK-COMPLETE" : "OK-PARTIAL");
    return 0;
}

int main(int argc, char **argv)
{
    if (getenv("LOG")) {
        gLog = fopen(getenv("LOG"), "ab");
        if (!gLog) oLog("[log] cannot open %s (continuing with stdout only)\n", getenv("LOG"));
    }
    if (argc < 2) {
        oLog("usage: RANGE=k %s <n> [threads] [ckfile]\n", argv[0]);
        oLog("       %s verify <ckfile>\n", argv[0]);
        return 1;
    }
    if (strcmp(argv[1], "verify") == 0) {
        if (argc < 3) { oLog("usage: %s verify <ckfile>\n", argv[0]); return 1; }
        return doVerify(argv[2]);
    }

    N = atoi(argv[1]);
    if (N < 4 || N > 30) { oLog("n must be in [4,30]\n"); return 1; }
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
    if (K >= 2) { MODE_CAS = 1; MODE_TRIE = 0; }

    int dStart = (N & 1) ? M + 1 : M;
    gDStart = dStart;
    dcBlock = dStart + 3;
    dcSuper = dcBlock - 1;
    if (K >= 2) { dcSuper = dStart + K; dcBlock = dcSuper + 3; }
    if (getenv("DCB")) dcBlock = atoi(getenv("DCB"));
    if (getenv("DCS")) dcSuper = atoi(getenv("DCS"));
    if (dcBlock >= N)  dcBlock = N - 1;
    if (dcSuper >= dcBlock) dcSuper = dcBlock - 1;
    if (dcSuper < dStart) dcSuper = dStart;
    // K>=2 时跨缝掩码必须包含下半前 K 行的列；dcSuper < dStart+K 时这些列在
    // 超块前缀时刻还没落子，掩码无法构造 —— 会静默少算，所以直接拒绝。
    if (K >= 2 && dcSuper < dStart + K) {
        oLog("[env] FATAL: DCS=%d below lower bound %d (=dStart+K); cross-seam conflicts would be missed. Refusing to run.\n",
                dcSuper, dStart + K);
        return 5;
    }

    if (getenv("CKBAK")) {
        gBakDir.assign(getenv("CKBAK"));
#if defined(_WIN32)
        _mkdir(gBakDir.c_str());
#else
        mkdir(gBakDir.c_str(), 0755);
#endif
        if (!gBakDir.empty() && (gBakDir.back() == '\\' || gBakDir.back() == '/')) gBakDir.pop_back();
    }
    if (getenv("CKBAK_PCT")) { int v = atoi(getenv("CKBAK_PCT")); if (v > 0 && v <= 100) gBakPct = v; }
    if (getenv("CKBAK_HOURS")) { int v = atoi(getenv("CKBAK_HOURS")); if (v >= 0) gBakHours = v; }
    if (getenv("CKBAK_VERIFY")) gBakVerifyFlag = atoi(getenv("CKBAK_VERIFY")) ? 1 : 0;
    if (getenv("CKBAK_KEEP")) { int v = atoi(getenv("CKBAK_KEEP")); if (v >= 1 && v <= 20) gBakKeep = v; }
    u64 bakMinTasks = 1000000ull;
    if (getenv("CKBAK_MIN")) { u64 v = (u64)atoll(getenv("CKBAK_MIN")); if (v >= 1) bakMinTasks = v; }
    if (getenv("CKFLUSH")) {
        u64 v = (u64)atoll(getenv("CKFLUSH"));
        if (v >= 256 && v <= (1u << 20)) gCkFlush = v;
    }
    u64 markEvery = 16384;
    if (getenv("MARK")) { u64 v = (u64)atoll(getenv("MARK")); if (v >= 1024) markEvery = v; }
    int statLevel = 1;
    if (getenv("STAT")) statLevel = atoi(getenv("STAT"));
    double maxSec = 0.0;
    if (getenv("MAXSEC")) maxSec = atof(getenv("MAXSEC"));
    bool relax = getenv("CKRELAX") && atoi(getenv("CKRELAX"));
    bool force = getenv("FORCE") && atoi(getenv("FORCE"));

    unsigned hw = thread::hardware_concurrency();
    int nthreads = (argc >= 3) ? atoi(argv[2]) : (int)hw;
    if (nthreads < 1) nthreads = 1;

    char ckpath[512];
    if (argc >= 4) snprintf(ckpath, sizeof ckpath, "%s", argv[3]);
    else snprintf(ckpath, sizeof ckpath, "ck_n%d_k%d.dat", N, K);
    if (getenv("CLEAN") && atoi(getenv("CLEAN"))) {
        remove(ckpath);
        std::string sp = std::string(ckpath) + ".idx"; remove(sp.c_str());
        if (!force) { std::string lp = std::string(ckpath) + ".lock"; remove(lp.c_str()); }
    }

    if (!lockAcquire(ckpath, force)) return 3;

    oLog("[env] build=%s n=%d k=%d threads=%d dcb=%d dcs=%d sym=%d ckflush=%llu mark=%llu stat=%d log=%s\n",
            BUILD_TAG, N, K, nthreads, dcBlock, dcSuper,
            !(getenv("SYM") && atoi(getenv("SYM")) == 0), (unsigned long long)gCkFlush,
            (unsigned long long)markEvery, statLevel, getenv("LOG") ? getenv("LOG") : "(none)");
    oLog("[env] start=%s ck=%s\n", nowStr(), ckpath);

    // CKDRY=1：只演练"打开 + 对账 + 续算判定"，不建任务表
    //（n=29 有 290,850,304 个 Task × 24 B ≈ 7 GB，小内存机器会 bad_alloc）
    if (getenv("CKDRY")) {
        u64 hd[CK_HDR]; u64 nt = 0; bool have = false;
        FILE *fz = fopen(ckpath, "rb");
        if (fz) { have = rdHeader(fz, hd); fclose(fz); }
        if (!have) { oLog("[ck] CKDRY: no readable header at %s, nothing to drill\n", ckpath); return 0; }
        nt = hd[3];
        oLog("[ck] CKDRY: header n=%llu k=%llu ntasks=%llu -> skip task enumeration (saves ~7GB)\n",
             (unsigned long long)hd[1], (unsigned long long)hd[2], (unsigned long long)nt);
        Ck ck0;
        ckOpen(ck0, ckpath, (u64)N, (u64)K, nt, (u64)dcBlock, (u64)dcSuper, relax ? 1 : 0);
        long long sz = -1;
        { FILE *f2 = fopen(ckpath, "rb"); if (f2) { fseek64(f2, 0, SEEK_END); sz = ftell64(f2); fclose(f2); } }
        oLog("[ck] CKDRY=1 -> resumed=%d baseRecs=%llu blocks=%llu base=%llu filesize=%lld, exit without computing\n",
             (int)gResumed, (unsigned long long)ck0.baseRecs, (unsigned long long)ck0.blocks,
             (unsigned long long)ck0.base, sz);
        return 0;
    }

    vector<Task> tasks;
    {
        auto te0 = chrono::steady_clock::now();
        bool useSym = !(getenv("SYM") && atoi(getenv("SYM")) == 0);
        if (useSym) {
            double est;
            if ((N & 1) == 0) est = (double)binom(N, M) / 4.0 * 1.02;
            else              est = (double)binom(N - 1, M) * (double)N / 4.0 * 1.02;
            tasks.reserve((size_t)est);
            tasks = enumReps();
        } else if ((N & 1) == 0) {
            vector<u64> combos;
            genCombos(1, M - 1, 1ull, combos);
            tasks.reserve(combos.size() + 16);
            for (u64 S : combos) tasks.push_back({-1, S, 2});
        } else {
            vector<u64> combos;
            genCombos(0, M, 0, combos);
            tasks.reserve(combos.size() * (size_t)(M + 1) + 16);
            for (int w = 0; w <= M; w++) {
                int wt = (w == M) ? 1 : 2;
                for (u64 S : combos) {
                    if (S & (1ull << w)) continue;
                    tasks.push_back({w, S, wt});
                }
            }
        }
        double te = chrono::duration<double>(chrono::steady_clock::now() - te0).count();
        u64 wsum = 0; for (const Task &t : tasks) wsum += (u64)t.wt;
        oLog("[enum] tasks=%zu wtsum=%llu enumTime=%.1fs memTask=%.1fMB\n",
                tasks.size(), (unsigned long long)wsum, te,
                (double)tasks.size() * sizeof(Task) / 1048576.0);
    }

    Ck ck;
    // ---- 自动备份：默认开启（同一块盘滚动保留 gBakKeep 份）----
    //   只对大算例生效（ntasks >= 1e6），小算例不产生垃圾文件；
    //   CKBAK=<目录> 指定目录，CKBAK=off 彻底关闭，CKBAK_PCT/HOURS/KEEP 调参。
    if (gBakDir.empty()) {
        const char *off = getenv("CKBAK");
        bool explicitOff = off && (!strcmp(off, "off") || !strcmp(off, "0"));
        if (!explicitOff && (u64)tasks.size() >= bakMinTasks) {
            gBakDir = std::string(ckpath) + ".bak";
#if defined(_WIN32)
            _mkdir(gBakDir.c_str());
#else
            mkdir(gBakDir.c_str(), 0755);
#endif
        }
    }
    if (!gBakDir.empty())
        oLog("[bak] dir=%s pct=%d%% hours=%d keep=%d（同盘：只防误删/写坏，不防磁盘本身故障）\n",
             gBakDir.c_str(), gBakPct, gBakHours, gBakKeep);

    ckOpen(ck, ckpath, (u64)N, (u64)K, (u64)tasks.size(),
           (u64)dcBlock, (u64)dcSuper, relax ? 1 : 0);
    // CKDRY=1：只做"打开/续算判定"（含核对、必要截断、位图重建），然后立刻退出，不计算。
    // 用于在不消耗算力的前提下演练恢复链路。
    if (getenv("CKDRY")) {
        long long sz = -1;
        { FILE *fz = fopen(ckpath, "rb"); if (fz) { fseek64(fz, 0, SEEK_END); sz = ftell64(fz); fclose(fz); } }
        oLog("[ck] CKDRY=1 -> resumed=%d baseRecs=%llu blocks=%llu base=%llu filesize=%lld, exit without computing\n",
             (int)gResumed, (unsigned long long)ck.baseRecs, (unsigned long long)ck.blocks,
             (unsigned long long)ck.base, sz);
        return 0;
    }
    if (!gBakDir.empty()) {
        double p0 = ck.ntasks ? 100.0 * (double)ck.baseRecs / (double)ck.ntasks : 0.0;
        gBakNextPct = p0 + (double)gBakPct;      // 续算时从当前完成度往后算档
        oLog("[bak] on dir=%s pct=%d%% hours=%d verify=%d next=%.1f%%\n",
             gBakDir.c_str(), gBakPct, gBakHours, gBakVerifyFlag, gBakNextPct);
    }

    auto t0 = chrono::steady_clock::now();

    atomic<size_t> next(0);
    atomic<size_t> ndone((size_t)ck.baseDone);
    atomic<bool>   gStop(false);
    vector<u64> threadCnt(nthreads, 0);
    vector<u64> threadNodeMax(nthreads, 0);

    // 全局统计（每 gCkFlush 个任务才更新一次）
    atomic<u64> gKeys(0), gQuery(0), gBlk(0), gSkip(0), gScan(0), gKS(0),
                gNSup(0), gDSup(0), gCovD(0), gCovK(0), gZsup(0), gZblk(0),
                gHit(0), gContrib(0);
    atomic<u64> gMarkTick(0);
    SpinLock logMu;
    // 打印用窗口快照（只有拿到 tick 门闩的线程访问）
    u64 snapQuery = 0, snapBlk = 0, snapScan = 0, snapEl = 0;

    const size_t ntask = tasks.size();
    const size_t ratio = (size_t)(markEvery / gCkFlush) ? (size_t)(markEvery / gCkFlush) : 1;

    auto tStart = chrono::steady_clock::now();

    thread mon([&]() {
        double lastPrint = 0.0;
        double prevD = 0.0, prevEl = 0.0;   // 滑动窗口：用最近一个窗口的速率算 ETA
        while (!gStop.load()) {
            this_thread::sleep_for(chrono::milliseconds(250));
            double elNow = chrono::duration<double>(chrono::steady_clock::now() - tStart).count();
            if (maxSec > 0.0 && elNow > maxSec) { gStop.store(true); break; }
            if (elNow - lastPrint < 60.0) continue;
            lastPrint = elNow;
            size_t d = ndone.load();
            double el = chrono::duration<double>(chrono::steady_clock::now() - tStart).count();
            double rate = (el > 1.0 && d > ck.baseDone) ? (double)(d - ck.baseDone) / el : 0.0;
            double eta = (rate > 0.0 && ntask > d) ? (double)(ntask - d) / rate : 0.0;
            double qs = el > 1.0 ? (double)gQuery.load() / el : 0.0;
            double sc = el > 1.0 ? (double)gScan.load() / el : 0.0;
            // 窗口速率：任务成本沿序号递增，总平均速率会把 ETA 严重低估
            double dD = (double)d - prevD, dE = el - prevEl;
            double rateWin = (dE > 1.0 && dD > 0.0) ? dD / dE : 0.0;
            double etaWin = (rateWin > 0.0 && (size_t)d < ntask) ? (double)(ntask - d) / rateWin : 0.0;
            prevD = (double)d; prevEl = el;
            char etaBuf[32];
            if (etaWin >= 86400.0)      snprintf(etaBuf, sizeof etaBuf, "%dd%02dh", (int)(etaWin / 86400.0), ((int)(etaWin / 3600.0)) % 24);
            else if (etaWin >= 3600.0)  snprintf(etaBuf, sizeof etaBuf, "%dh%02dm", (int)(etaWin / 3600.0), ((int)(etaWin / 60.0)) % 60);
            else if (etaWin > 0.0)      snprintf(etaBuf, sizeof etaBuf, "%dm", (int)(etaWin / 60.0));
            else                        snprintf(etaBuf, sizeof etaBuf, "-");
            logMu.lock();
            oLog("[prog] %zu/%zu (%.2f%%) el=%.0fs eta=%s rateWin=%.2f t/s (avg %.2f) q/s=%.3e scan/s=%.3e ck=%lluMB count=%llu\n",
                    d, ntask, ntask ? 100.0 * (double)d / (double)ntask : 0.0,
                    el, etaBuf, rateWin, rate, qs, sc,
                    (unsigned long long)((d * 16ull + 64ull) / 1048576ull),
                    (unsigned long long)(ck.base + gContrib.load()));
            logMu.unlock();
        }
    });

    vector<thread> pool;
    for (int t = 0; t < nthreads; t++) {
        pool.emplace_back([&, t]() {
            Ctx c;
            // 线程本地增量
            u64 lKeys = 0, lQuery = 0, lBlk = 0, lSkip = 0, lScan = 0, lKS = 0;
            u64 lNSup = 0, lDSup = 0, lCovD = 0, lCovK = 0, lZsup = 0, lZblk = 0;
            u64 lHit = 0, lContrib = 0;
            size_t pend = 0;
            auto flushLocal = [&]() {
                gKeys.fetch_add(lKeys);   gQuery.fetch_add(lQuery); gBlk.fetch_add(lBlk);
                gSkip.fetch_add(lSkip);   gScan.fetch_add(lScan);   gKS.fetch_add(lKS);
                gNSup.fetch_add(lNSup);   gDSup.fetch_add(lDSup);
                gCovD.fetch_add(lCovD);   gCovK.fetch_add(lCovK);
                gZsup.fetch_add(lZsup);   gZblk.fetch_add(lZblk);
                gHit.fetch_add(lHit);     gContrib.fetch_add(lContrib);
                lKeys = lQuery = lBlk = lSkip = lScan = lKS = 0;
                lNSup = lDSup = lCovD = lCovK = lZsup = lZblk = 0;
                lHit = lContrib = 0;
            };
            for (;;) {
                if (gStop.load()) break;
                size_t i = next.fetch_add(1);
                if (i >= ntask) break;
                if (ck.done[i >> 3] & (1u << (i & 7))) continue;

                u64 b0 = c.blk, s0 = c.blkSkip, sc0 = c.scans, k0 = c.kSkip, nk0 = c.nk;
                u64 q0 = c.queries, ns0 = c.nsuper, ds0 = c.dsup, cd0 = c.covD, ck0 = c.covK;
                u64 zs0 = c.zsup.size(), zb0 = c.zblk.size();

                solveTask(tasks[i], c);
                u64 contrib = c.cnt * (u64)tasks[i].wt;
                threadCnt[t] += contrib;

                lKeys += c.nk - nk0;        lQuery += c.queries - q0;
                lBlk  += c.blk - b0;        lSkip  += c.blkSkip - s0;
                lScan += c.scans - sc0;     lKS    += c.kSkip - k0;
                lNSup += c.nsuper - ns0;    lDSup  += c.dsup - ds0;
                lCovD += c.covD - cd0;      lCovK  += c.covK - ck0;
                lZsup += c.zsup.size();     lZblk  += c.zblk.size();
                lHit  += c.cnt;             lContrib += contrib;

                ckPut(ck, (u64)i, contrib);
                ndone.fetch_add(1);

                if (++pend >= gCkFlush) {
                    pend = 0;
                    flushLocal();
                    u64 tick = gMarkTick.fetch_add(1) + 1;
                    if (tick % ratio == 0 && statLevel >= 1) {
                        logMu.lock();
                        u64 q = gQuery.load(), kk = gKeys.load(), bl = gBlk.load(), scn = gScan.load();
                        size_t d = ndone.load();
                        double el = chrono::duration<double>(chrono::steady_clock::now() - tStart).count();
                        double dq = (double)(q - snapQuery);
                        fprintf(stderr,
                          "[mark] done=%zu pct=%.2f%% count=%llu el=%.0fs | keys=%llu q=%llu blk=%llu skip=%llu ksup=%llu nsup=%llu scan=%llu | win: q=%llu blk=%llu scan=%llu ms=%.0f | perTask(keys=%.0f q=%.0f blk=%.0f scan=%.0f)\n",
                          d, ntask ? 100.0 * (double)d / (double)ntask : 0.0,
                          (unsigned long long)(ck.base + gContrib.load()), el,
                          (unsigned long long)kk, (unsigned long long)q,
                          (unsigned long long)bl, (unsigned long long)gSkip.load(),
                          (unsigned long long)gKS.load(), (unsigned long long)gNSup.load(),
                          (unsigned long long)scn,
                          (unsigned long long)(q - snapQuery), (unsigned long long)(bl - snapBlk),
                          (unsigned long long)(scn - snapScan), (el - snapEl) * 1000.0,
                          (double)kk / (double)d, (double)q / (double)d,
                          (double)bl / (double)d, (double)scn / (double)d);
                        logMu.unlock();
                        snapQuery = q; snapBlk = bl; snapScan = scn; snapEl = el;
                    }
                }
            }
            flushLocal();
            threadNodeMax[t] = c.nodeMax;
        });
    }
    for (auto &th : pool) th.join();
    gStop.store(true);
    mon.join();

    u64 nodeMaxAll = 0;
    for (u64 v : threadNodeMax) if (v > nodeMaxAll) nodeMaxAll = v;
    ckClose(ck);
    if (gLockFd >= 0) {
#if defined(_WIN32)
        _close(gLockFd);
#else
        close(gLockFd);
#endif
        remove(gLockPath.c_str());
        gLockFd = -1;
    }

    u64 total = ck.base;
    for (u64 v : threadCnt) total += v;

    auto t1 = chrono::steady_clock::now();
    double sec = chrono::duration<double>(t1 - t0).count();
    bool complete = (ndone.load() >= ntask);

    u64 gk = gKeys.load(), gq = gQuery.load(), gb = gBlk.load(), gs = gSkip.load(),
        gsc = gScan.load(), gks = gKS.load(), gns = gNSup.load(), gds = gDSup.load(),
        gcd = gCovD.load(), gck = gCovK.load(), gzs = gZsup.load(), gzb = gZblk.load(),
        ghi = gHit.load();
    u64 gbskip = gs - gcd - gck;   // 块级掩码拒绝数
    unsigned long long fcnt = gFsyncCnt.load(), fns = gFsyncNs.load();

    printf("RESULT n=%d k=%d count=%llu time=%.3f time_total=%.1f threads=%d tasks=%zu keys=%llu keysPerDoneTask=%.2f blk=%llu skip=%llu kskip=%llu scans=%llu resumed=%zu\n",
           N, K, (unsigned long long)total, sec, (double)gPrevRunMs / 1000.0 + sec, nthreads, ntask,
           (unsigned long long)gk,
           (ndone.load() > ck.baseDone) ? (double)gk / (double)(ndone.load() - ck.baseDone) : 0.0,
           (unsigned long long)gb, (unsigned long long)gs,
           (unsigned long long)gks, (unsigned long long)gsc,
           ck.baseDone);
    printf("STAT n=%d k=%d build=%s threads=%d dcb=%d dcs=%d ckflush=%llu "
           "tasks_total=%zu tasks_resume=%zu tasks_run=%zu complete=%d "
           "count=%llu count_base=%llu count_session=%llu "
           "keys=%llu keysPerDoneTask=%.2f zsupTotal=%llu zblkTotal=%llu "
           "zsupPerTask=%.1f zblkPerTask=%.1f queries=%llu hits=%llu scans=%llu "
           "nsuper=%llu nsuperPerQuery=%.2f nsuperHitD=%llu nsuperHitK=%llu "
           "blk=%llu covD=%llu covK=%llu blkTest=%llu blkMaskRej=%llu "
           "dskipPct=%.3f kskipPct=%.3f bskipPct=%.3f "
           "fsyncCnt=%llu fsyncMs=%.1f fsyncPct=%.3f "
           "elapsed=%.1f elapsed_total=%.1f rateTask=%.2f rateQuery=%.3e\n",
           N, K, BUILD_TAG, nthreads, dcBlock, dcSuper, (unsigned long long)gCkFlush,
           ntask, (size_t)ck.baseDone, ndone.load() - ck.baseDone, complete ? 1 : 0,
           (unsigned long long)total, (unsigned long long)ck.base,
           (unsigned long long)(total - ck.base),
           (unsigned long long)gk, (double)gk / (double)(ndone.load() - ck.baseDone),
           (unsigned long long)gzs, (unsigned long long)gzb,
           (double)gzs / (double)ndone.load(), (double)gzb / (double)ndone.load(),
           (unsigned long long)gq, (unsigned long long)ghi, (unsigned long long)gsc,
           (unsigned long long)gns, gq ? (double)gns / (double)gq : 0.0,
           (unsigned long long)gds, (unsigned long long)gks,
           (unsigned long long)gb, (unsigned long long)gcd, (unsigned long long)gck,
           (unsigned long long)(gb - gcd - gck), (unsigned long long)gbskip,
           gb ? 100.0 * (double)gcd / (double)gb : 0.0,
           gb ? 100.0 * (double)gck / (double)gb : 0.0,
           gb ? 100.0 * (double)gbskip / (double)gb : 0.0,
           fcnt, (double)fns / 1e6, (sec > 0.0) ? 100.0 * (double)fns / 1e9 / sec : 0.0,
           sec, (double)gPrevRunMs / 1000.0 + sec, (double)(ndone.load() - ck.baseDone) / sec, sec > 0 ? (double)gq / sec : 0.0);

    // ---- 三方对账：内存累计 vs ck 记录重算 ----
    int vrc = doVerify(ckpath);
    printf("[ck] reconcile mem=%llu file_check_rc=%d\n", (unsigned long long)total, vrc);
    return complete ? 0 : 7;   // 7 = 正常停下但未跑完（供批处理判断是否继续续算）
}
