// ============================================================
// L3o.cpp —— range-3 leprechaun 原版计数程序（L(n), OEIS A343905）
//
// 从 L3.cpp 派生的 k=3 原版专用版：保留 L3.cpp 的全部工程基建
//（STAT / CKPT / START-STRIDE / 同口径分类计数），但奇数路径回退为
// 服务器 nqp_range_ck.cpp 的【原版 (w,S) 结构】：
//   任务 = (w, S)：中心行 (M,w) 显式枚举，上半 M 行列集 S，
//   下半列集 D = [N]\(S∪{w})，G4 四元轨道（k0/kR/kC/kRC）完整约化 /4。
//   中心行对上半的窗口约束由 gW/gRowLo 常量掩码施加，
//   对下半的窗口约束由 dfsDown 初值 cp1=w 施加，
//   对角约束由 base1/base2 直查（不经 rawKey 截断）。
//
// 为什么要这版：本机 L3（中心行并入）与服务器原版的跨机对照显示，
// 并入的墙钟收益随奇数 n 单调恶化（n=23 +1.28× → n=25 −1.09× →
// n=27 −1.42×，见 01_论文/框架设计/k3双版本对照分析_20261204.md）。
// 本程序在同一台 M1 上跑原版结构，与 L3 构成严格同机 A/B 对照，
// 并与服务器原版构成跨机同结构对照（tasks/keys/blk/scans 应逐位相同）。
//
// 计数器口径说明：
//   blk / scans / queries 与 L3、服务器版完全同口径（跨程序可比）；
//   dskip/kskip/bskip 按【块数 nb】累加（与 L3 一致；服务器版 kskip
//   按超块计，两者不可比——见对照分析文档）。
//
// K=3 原版跨缝公式（奇数 n，切缝 M|M+1，上半 0..M-1，下半 M+1..N-1）：
//   上半尾行 M-i（i≥1），下半行 M+1+j，跨缝距离 d = i+j+1。
//   约束 d ≤ 3 ⇔ i+j ≤ 2 ⇔ i∈{1,2}: j ≤ 2-i。
//   S_j = ⋃_{t=0}^{j} W_3[p_t]（p_t = 下半第 t 行的列），
//   冲突 ⇔ (q_1∈S_1) ∨ (q_2∈S_0)，即 (U[0]&S.s[1]) ∨ (U[1]&S.s[0])。
//   （统一式：off=(n&1)，i'=0..K-off-1：U[i']&S.s[K-off-1-i']，
//    偶数 off=0 时与 L3 的 i=0 查 S_2、i=1 查 S_1、i=2 查 S_0 等价。）
//
// 运行: ./L3o <n> [线程数] [ckpt路径]
//   环境变量（可选）：STAT=1 诊断输出；START/STRIDE 任务切分；
//                    CKPT 检查点路径（优先于 argv[3]）；SYM=0 关闭约化。
//   每 60 秒向 stderr 输出一行 [prog] 进度（含 eta）。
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
static u32 WK[4][32];                    // WK[j][c] = { c-j .. c+j } 内的列（j≤3）

// ---------------- 检查点 / 任务切分 ----------------
// START/STRIDE: 任务按 i%STRIDE==START 切分，便于多机分摊
// CKPT: 检查点文件路径；每完成 CHECK_EVERY 个任务原子落盘一次（含已完成 subtotal）
static int START_TASK = 0, STRIDE_TASK = 1;
static const char *CKPT = nullptr;
static int CHECK_EVERY = 2000;            // 可用 CKEVERY 环境变量调大（大 n 减落盘开销）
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

struct Ctx {
    vector<u64>    keys;
    vector<ZBlock> zblk;
    vector<ZSuper> zsup;
    u64 cnt = 0, queries = 0, nk = 0, nodeMax = 0;
    u64 blk = 0, blkSkip = 0, scans = 0;
    u64 dSkip = 0;   // 超块层对角跳（S.com & auKey），按块数nb累加
    u64 kSkip = 0;   // 超块层窗口跳，按块数nb累加（L3 口径；服务器版按超块计）
    u64 bSkip = 0;   // 块层对角跳（zblk[b].com & auKey），按块数累加
    u64 zsupMax = 0, zblkMax = 0, keysMax = 0;
    int gW = -1, gRowLo = 1 << 30;   // 原版奇数：中心行 (M,w) 对上半的常量约束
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

// 距离 ≤ 3 的禁列掩码
static inline u32 badMask(int cp1, int cp2, int cp3)
{
    u32 b = 0;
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
    const u64 *kp = c.keys.data();
    u64 local = 0;
    // 原版跨缝式：off=(n&1)，i'=0..K-off-1 检查 U[i'] & S.s[K-off-1-i']
    //   偶数 off=0：U[0]&s[2] | U[1]&s[1] | U[2]&s[0]（与 L3 相同）
    //   奇数 off=1：U[0]&s[1] | U[1]&s[0]（上半尾行是 M-1，中心行约束已由
    //              gW/gRowLo 与 dfsDown 初值 cp1=w 承载，不经此式）
    const int off = (N & 1) ? 1 : 0;
    const int lim = K - off;
    for (size_t sp = 0; sp < c.zsup.size(); sp++) {
        const ZSuper &S = c.zsup[sp];
        u32 nb = S.b1 - S.b0;
        // 第一跳：超块对角公共键
        if (S.com & auKey) { c.blk += nb; c.blkSkip += nb; c.dSkip += nb; continue; }
        // 第二跳：跨缝窗口
        {
            int hit = 0;
            for (int i = 0; i < lim; i++)
                if (U[i] & S.s[K - off - 1 - i]) { hit = 1; break; }
            if (hit) { c.blk += nb; c.blkSkip += nb; c.kSkip += nb; continue; }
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
    // 原版奇数：中心行 (M,gW) 对上半行 M-1..M-3 的窗口约束是任务常量
    if (row >= c.gRowLo) avail &= ~(int)WK[3][c.gW];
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
    dfsDown(c, M, 0, 0, 0, Lmask, 0, 0, -1, -1, -1);
    if (c.zsup.size() > c.zsupMax) c.zsupMax = c.zsup.size();
    if (c.zblk.size() > c.zblkMax) c.zblkMax = c.zblk.size();
    if (c.keys.size() > c.keysMax) c.keysMax = c.keys.size();
    c.cnt = 0;
    c.gW = -1; c.gRowLo = 1 << 30;
    collectUp(c, 0, M, 0, 0, 0, (int)Smask, 0, 0, 0, 0, -1, -1, -1);
}

// 原版奇数：中心行 (M,w) 显式枚举
static void solveOdd(Ctx &c, int w, u64 Smask)
{
    u64 base1 = 1ull << (M - w + N - 1);   // 中心行对角位（直查，不经 rawKey）
    u64 base2 = 1ull << (M + w);
    int Lmask = (int)(FULLMASK ^ Smask ^ (1ull << w));
    c.keys.clear(); c.zblk.clear(); c.zsup.clear();
    // 中心行 (M,w) 对下半行 M+1..M+3 的约束是任务常量：dfsDown 初值 cp1=w
    c.gW = w;
    c.gRowLo = M - K;                       // 上半行 ≥ M-3 与中心行距离 ≤ 3
    dfsDown(c, M + 1, (1 << w), (1 << w) << 1, (1 << w) >> 1, Lmask, 0, 0, w, -1, -1);
    if (c.zsup.size() > c.zsupMax) c.zsupMax = c.zsup.size();
    if (c.zblk.size() > c.zblkMax) c.zblkMax = c.zblk.size();
    if (c.keys.size() > c.keysMax) c.keysMax = c.keys.size();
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
        // 原版：任务 = (w, S)，中心行 (M,w) 显式枚举，G4 四元轨道完整约化。
        //   k0=(w,S)  kR=(w,T^S)  kC=(N-1-w,revN(S))  kRC=(N-1-w,revN(T^S))
        //   与服务器 nqp_range_ck.cpp 的枚举顺序完全一致
        //  （w 从 0 到 N-1，每个 w 内 Sc 组合升序），保证任务序列逐位对齐。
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
    if (argc < 2) { fprintf(stderr, "usage: %s <n> [threads] [ckpt]\n", argv[0]); return 1; }
    N = atoi(argv[1]);
    if (N < 4 || N > 30) { fprintf(stderr, "n must be in [4,30]\n"); return 1; }
    FULLMASK = (N >= 31) ? -1 : ((1 << N) - 1);
    M = N / 2;

    int lo, hi;
    if ((N & 1) == 0) { lo = M; hi = 3 * M - 2; }
    else {
        // 原版奇数：中心行对角位由 base1/base2 直查，不经 rawKey 截断，
        // 故 key 位范围保持原版 [M+1, 3M-1]（比并入版 [M,3M] 窄一位）。
        lo = M + 1; hi = 3 * M - 1;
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
    if (getenv("START")) START_TASK = atoi(getenv("START"));
    if (getenv("STRIDE")) STRIDE_TASK = atoi(getenv("STRIDE"));
    if (STRIDE_TASK < 1) STRIDE_TASK = 1;
    if (START_TASK < 0 || START_TASK >= STRIDE_TASK) START_TASK = 0;
    CKPT = getenv("CKPT");
    if (!CKPT && argc >= 4) CKPT = argv[3];
    if (getenv("CKEVERY")) {
        int v = atoi(getenv("CKEVERY"));
        if (v > 0) CHECK_EVERY = v;
    }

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
        // 无约化：中心行 w 全枚举 + 上半列集 S 全枚举（S 不含 w）
        for (int w = 0; w <= M; w++) {
            vector<u64> combos;
            genCombos(0, M, 0, combos);
            int wt = (w == M) ? 1 : 2;
            for (u64 S : combos) {
                if (S & (1ull << w)) continue;
                tasks.push_back({w, S, wt});
            }
        }
    }

    // ---- 任务切分：本进程只处理全局索引 i%STRIDE==START 的任务 ----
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
    atomic<size_t> progDone(doneCount);      // 进度计数（含续跑已完成）
    atomic<bool>   stopMon(false);
    vector<u64> threadCnt(nthreads, 0);
    atomic<u64> tQ(0), tK(0), tBlk(0), tSkip(0), tScan(0), tKS(0);
    atomic<u64> tDSkip(0), tBSkip(0);
    atomic<u64> tZsupMax(0), tZblkMax(0), tKeysMax(0);
    vector<vector<TaskStat>> perThread(nthreads);
    atomic<size_t> doneSeq(0);
    const size_t ntask = tasks.size();

    // 进度监视线程：每 60 秒一行 [prog]（含 eta）——借鉴服务器 ck 版
    thread mon([&]() {
        while (!stopMon.load()) {
            for (int s = 0; s < 240; s++) {
                this_thread::sleep_for(chrono::milliseconds(250));
                if (stopMon.load()) return;
            }
            size_t d = progDone.load();
            double el = chrono::duration<double>(chrono::steady_clock::now() - t0).count();
            double rate = (el > 1.0 && d > 0) ? (double)d / el : 0.0;
            double eta = (rate > 0.0 && sliceLen > d) ? (double)(sliceLen - d) / rate : 0.0;
            fprintf(stderr, "[prog] %zu/%zu (%.2f%%) elapsed=%.0fs eta=%.0fs\n",
                    d, sliceLen, sliceLen ? 100.0 * (double)d / (double)sliceLen : 0.0,
                    el, eta);
        }
    });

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
                progDone.fetch_add(1);
                // 周期性检查点：每 CHECK_EVERY 个新完成任务落盘一次
                if (CKPT && (doneSeq.fetch_add(1) + 1) % CHECK_EVERY == 0)
                    writeCkpt(CKPT, done, contrib);
            }
            tQ.fetch_add(c.queries); tK.fetch_add(c.nk);
            tBlk.fetch_add(c.blk); tSkip.fetch_add(c.blkSkip); tScan.fetch_add(c.scans);
            tKS.fetch_add(c.kSkip); tDSkip.fetch_add(c.dSkip); tBSkip.fetch_add(c.bSkip);
            if (c.zsupMax > tZsupMax.load()) tZsupMax.store(c.zsupMax);
            if (c.zblkMax > tZblkMax.load()) tZblkMax.store(c.zblkMax);
            if (c.keysMax > tKeysMax.load()) tKeysMax.store(c.keysMax);
        });
    }
    for (auto &th : pool) th.join();
    stopMon.store(true);
    mon.join();
    // 用 contrib 汇总，避免重复计入续跑部分
    total = 0;
    for (size_t j = 0; j < sliceLen; j++) if (done[j]) total += contrib[j];
    if (CKPT) writeCkpt(CKPT, done, contrib);   // 最终落盘

    auto t1 = chrono::steady_clock::now();
    double sec = chrono::duration<double>(t1 - t0).count();
    u64 blkv = tBlk.load(), dsv = tDSkip.load(), ksv = tKS.load(), bsv = tBSkip.load();
    printf("RESULT n=%d k=%d count=%llu time=%.3f threads=%d tasks=%zu slice=%zu start=%d stride=%d keys=%llu keysPerTask=%.1f blk=%llu skip=%llu scans=%llu\n",
           N, K, (unsigned long long)total, sec, nthreads, ntask,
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
    printf("SHAPE zsupMax=%llu zblkMax=%llu keysMax=%llu\n",
           (unsigned long long)tZsupMax.load(), (unsigned long long)tZblkMax.load(),
           (unsigned long long)tKeysMax.load());

    if (STAT) {
        vector<TaskStat> all;
        for (auto &v : perThread) all.insert(all.end(), v.begin(), v.end());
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
                printf("[idx%llu w%llu k%llu b%llu q%llu] ", (unsigned long long)s.idx,
                       (unsigned long long)s.wt, (unsigned long long)s.keys,
                       (unsigned long long)s.blk, (unsigned long long)s.qry);
            }
            printf("\n");
        };
        report("keys", 0);
        report("blk", 1);
        report("qry", 2);
        u64 hb[32] = {0};
        for (auto &s : all) { int b = 0; u64 v = s.keys; while (v >>= 1) b++; if (b > 31) b = 31; hb[b]++; }
        printf("STAT keys_log2_hist: ");
        for (int b = 0; b < 32; b++) if (hb[b]) printf("2^%d:%llu ", b, (unsigned long long)hb[b]);
        printf("\n");
    }
    return 0;
}
