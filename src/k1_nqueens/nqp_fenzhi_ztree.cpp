// ============================================================
// nqp_fenzhi_ztree.cpp — 分治回溯 × 位运算 × 匹配侧"前缀自然分块"
//
// 与 nqp_fenzhi_zmap 的区别(本版核心): 下半布局表不再"生成后排序
// 分块", 而是在下半 DFS 本身按固定深度切块 ——
//   * 子树入口处前缀已占的对角线位, 是该子树全部叶子的公共位;
//   * DFS 天然把同一前缀的叶子聚成连续一段, 无需排序/位重排/物理
//     重排, buildZone 阶段为零;
//   * 超块 = 块深度的父层子树(DCS=DCB-1), 块组天然对应同一父节点,
//     其前缀公共位随块深度加深而变强。
// 四层跳过结构: 超块跳过 → 块跳过 → 键级预筛(8B) → 完整判定(16B)。
//
// 键打包: 重叠区间内 D1/D2 位拼成一个 8B 键(rawKey), 纯重叠测试
//   与位序无关, 故无需按上半频率重排位序(那是排序聚簇才需要的)。
//   块/超块结构压缩到 16B, 与 zmap 相同。
//
// 正确性: 跳过条件用的是"真实公共位的子集"(前缀位), 子集与上半
//   键相交 ⇒ 全块冲突; 不相交时块不被跳过, 幸存者仍逐条判定,
//   与逐条判定等价, 不漏不错。
//
// 奇数改进: 中间皇后(行 M 列 w)的列与对角线直接并入下半 DFS 的
//   初始 colMask/ld/rd 剪枝, 冲突布局根本不生成(原版生成后线性
//   过滤), 生成阶段更省。
//
// 切块深度: 环境变量 DCB(块深度, 默认 M+3)、DCS(超块深度, 默认
//   DCB-1)。深度越浅块越大、公共位越少; 越深反之。可扫描取优。
//
// 编译: clang++ -O3 -std=c++17 -o nqp_fenzhi_ztree nqp_fenzhi_ztree.cpp
// 运行: ./nqp_fenzhi_ztree <n>   (4<=n<=24)
// ============================================================
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#include <chrono>
using namespace std;
static inline double now_s() { return chrono::duration<double>(chrono::steady_clock::now().time_since_epoch()).count(); }
typedef uint64_t u64;
typedef uint32_t u32;

static int N, M, FULLMASK;
static u64 g_checks, g_scan, g_blk, g_blkSkip, g_sumL;
static double g_tDown, g_tUp, g_tZone, g_tJoin;

static vector<u64> down1, down2, zkey;   // 下半布局: 绝对 D1/D2 掩码 + 8B 重叠键
static vector<u64> up1, up2;             // 上半布局(先枚举存储)

static u64 m1, m2;                       // D1/D2 重叠位掩码
static int lo1, lo2, S2;
static int dcSuper, dcBlock;             // 超块/块切换深度(绝对行号)

struct ZBlock { u64 com; u32 beg, end; };   // 16B/块
struct ZSuper { u64 com; u32 b0, b1;  };    // 16B/超块
static vector<ZBlock> zblk;
static vector<ZSuper> zsup;

static u64 rawKey(u64 a1, u64 a2)
{
    return (((a1 & m1) >> lo1) << S2) | ((a2 & m2) >> lo2);
}

// ---------- 下半棋盘: 位运算回溯 + 深度自然分块 ----------
static void dfsDown(int row, int colMask, int ld, int rd, int allowed,
                    u64 a1, u64 a2)
{
    if (row == dcSuper) {                        // 进入超块子树: 前缀公共位
        zsup.push_back({ rawKey(a1, a2), (u32)zblk.size(), 0 });
        int avail = allowed & ~(colMask | ld | rd);
        while (avail) {
            int bit = avail & (-avail); avail ^= bit;
            int c = __builtin_ctz(bit);
            dfsDown(row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1,
                    allowed,
                    a1 | (1ull << (row - c + N - 1)),
                    a2 | (1ull << (row + c)));
        }
        zsup.back().b1 = (u32)zblk.size();
        return;
    }
    if (row == dcBlock) {                        // 进入块子树: 前缀公共位
        zblk.push_back({ rawKey(a1, a2), (u32)down1.size(), 0 });
        int avail = allowed & ~(colMask | ld | rd);
        while (avail) {
            int bit = avail & (-avail); avail ^= bit;
            int c = __builtin_ctz(bit);
            dfsDown(row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1,
                    allowed,
                    a1 | (1ull << (row - c + N - 1)),
                    a2 | (1ull << (row + c)));
        }
        zblk.back().end = (u32)down1.size();
        return;
    }
    if (row == N) {
        down1.push_back(a1);
        down2.push_back(a2);
        zkey.push_back(rawKey(a1, a2));
        return;
    }
    int avail = allowed & ~(colMask | ld | rd);
    while (avail) {
        int bit = avail & (-avail); avail ^= bit;
        int c = __builtin_ctz(bit);
        dfsDown(row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1,
                allowed,
                a1 | (1ull << (row - c + N - 1)),
                a2 | (1ull << (row + c)));
    }
}

// ---------- 上半棋盘: 枚举并存储(叶子处先过中间皇后冲突) ----------
static void collectUp(int row, int rowEnd, int colMask, int ld, int rd,
                      int allowed, u64 a1, u64 a2, u64 base1, u64 base2)
{
    if (row == rowEnd) {
        if ((a1 & base1) | (a2 & base2)) return;     // 与中间皇后冲突(仅奇 n)
        up1.push_back(a1);
        up2.push_back(a2);
        return;
    }
    int avail = allowed & ~(colMask | ld | rd);
    while (avail) {
        int bit = avail & (-avail); avail ^= bit;
        int c = __builtin_ctz(bit);
        collectUp(row + 1, rowEnd, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1,
                  allowed,
                  a1 | (1ull << (row - c + N - 1)),
                  a2 | (1ull << (row + c)), base1, base2);
    }
}

// ---------- 生成 [start, N) 列中选 need 个的全部组合(位掩码) ----------
static void genCombos(int start, int need, u64 cur, vector<u64> &out)
{
    if (need == 0) { out.push_back(cur); return; }
    if (N - start < need) return;
    for (int c = start; c <= N - need; c++)
        genCombos(c + 1, need - 1, cur | (1ull << c), out);
}

// ============================================================
// 对称群 G4 = {id, C(左右镜像), R(上下反射=列集取补), RC(180° 旋转)}
//   对偶 n: count(S) = count(C S) = count(R S) = count(RC S)
//   对奇 n: 中间皇后列 w 一并变换, S 在"非中间列"内取补。
// 轨道约化: 每个轨道只算一次, 权重 = 轨道大小(自对称稳定子自动降权),
//   相比"半枚举×2"再省一倍。
// ============================================================
static inline u64 revN(u64 x)          // n 位内左右镜像
{
    u64 r = 0;
    for (int i = 0; i < N; i++) if ((x >> i) & 1) r |= 1ull << (N - 1 - i);
    return r;
}

struct Rep { int w; u64 S; int wt; };   // w=-1: 偶皇后

static vector<Rep> enumReps()
{
    vector<Rep> reps;
    if ((N & 1) == 0) {
        u64 S = (1ull << M) - 1;                     // Gosper: 最小 M 位全 1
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
            u64 T = (u64)FULLMASK ^ (1ull << w);      // 非中间列
            u64 Sc = (1ull << M) - 1;                 // 紧凑空间(N-1 位)的 M 子集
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

// ---------- 单个上半布局的拼接(超块跳过 + 块跳过 + 键预筛 + 完整判定) ----------
static u64 joinOne(u64 a1, u64 a2)
{
    u64 auKey = rawKey(a1, a2);
    u64 local = 0;
    const ZSuper *zs = zsup.data();
    const ZBlock *zb = zblk.data();
    for (size_t sp = 0; sp < zsup.size(); sp++) {
        if (zs[sp].com & auKey) {                          // 整组块必然冲突
            g_blk += zs[sp].b1 - zs[sp].b0;
            g_blkSkip += zs[sp].b1 - zs[sp].b0;
            continue;
        }
        for (u32 b = zs[sp].b0; b < zs[sp].b1; b++) {
            ++g_blk;
            if (zb[b].com & auKey) { ++g_blkSkip; continue; }   // 整块必然冲突
            const u32 e0 = zb[b].end;
            for (u32 t = zb[b].beg; t < e0; t++) {
                ++g_scan;
                if (zkey[t] & auKey) continue;             // 键级预筛(8B)
                ++g_checks;
                local += (((a1 & down1[t]) | (a2 & down2[t])) == 0);
            }
        }
    }
    return local;
}

// ---------- 偶皇后: 上半列集 S(必含列0), 下半列集为其补集 ----------
static u64 solveEvenPartition(u64 Smask)
{
    int Lmask = (int)(FULLMASK ^ Smask);
    down1.clear(); down2.clear(); zkey.clear();
    zblk.clear(); zsup.clear();
    double t0 = now_s();
    dfsDown(M, 0, 0, 0, Lmask, 0, 0);
    g_tDown += now_s() - t0;
    g_sumL += down1.size();
    up1.clear(); up2.clear();
    t0 = now_s();
    collectUp(0, M, 0, 0, 0, (int)Smask, 0, 0, 0, 0);
    g_tUp += now_s() - t0;
    t0 = now_s();
    g_tZone += now_s() - t0;                 // 分块已在 DFS 内完成, 此处为 0
    t0 = now_s();
    u64 cnt = 0;
    for (size_t i = 0; i < up1.size(); i++)
        cnt += joinOne(up1[i], up2[i]);
    g_tJoin += now_s() - t0;
    return cnt;
}

// ---------- 奇皇后: 中间行皇后在列 w, 上半列集 S ----------
static u64 solveOddPartition(int w, u64 Smask)
{
    u64 base1 = 1ull << (M - w + N - 1);
    u64 base2 = 1ull << (M + w);
    int Lmask = (int)(FULLMASK ^ Smask ^ (1ull << w));
    down1.clear(); down2.clear(); zkey.clear();
    zblk.clear(); zsup.clear();
    double t0 = now_s();
    // 中间皇后的列与对角线并入初始剪枝: 冲突布局根本不生成
    dfsDown(M + 1, (1 << w), (1 << w) << 1, (1 << w) >> 1, Lmask, 0, 0);
    g_tDown += now_s() - t0;
    g_sumL += down1.size();
    up1.clear(); up2.clear();
    t0 = now_s();
    collectUp(0, M, 0, 0, 0, (int)Smask, 0, 0, base1, base2);
    g_tUp += now_s() - t0;
    t0 = now_s();
    g_tZone += now_s() - t0;
    t0 = now_s();
    u64 cnt = 0;
    for (size_t i = 0; i < up1.size(); i++)
        cnt += joinOne(up1[i], up2[i]);
    g_tJoin += now_s() - t0;
    return cnt;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s <n>  (4<=n<=24)\n", argv[0]); return 1; }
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

    // 切块深度: 默认块 = 下半第 3 行后, 超块 = 其父层
    int dStart = (N & 1) ? M + 1 : M;
    dcBlock = dStart + 3;
    dcSuper = dcBlock - 1;
    if (getenv("DCB")) dcBlock = atoi(getenv("DCB"));
    if (getenv("DCS")) dcSuper = atoi(getenv("DCS")); else dcSuper = dcBlock - 1;
    if (dcBlock >= N)  dcBlock = N - 1;
    if (dcSuper >= dcBlock) dcSuper = dcBlock - 1;
    if (dcSuper < dStart) dcSuper = dStart;

    auto t0 = chrono::steady_clock::now();
    u64 total = 0;
    bool useSym = !(getenv("SYM") && atoi(getenv("SYM")) == 0);

    if (useSym) {
        // 四元对称群轨道约化: 每轨道算一次, 权重 = 轨道大小
        vector<Rep> reps = enumReps();
        for (size_t i = 0; i < reps.size(); i++) {
            u64 c = (reps[i].w < 0) ? solveEvenPartition(reps[i].S)
                                    : solveOddPartition(reps[i].w, reps[i].S);
            total += c * (u64)reps[i].wt;
        }
        printf("  symmetry: reps=%zu (G4 orbits, weight=orbit size)\n", reps.size());
    } else if ((N & 1) == 0) {
        vector<u64> combos;
        genCombos(1, M - 1, 1ull, combos);
        for (size_t i = 0; i < combos.size(); i++)
            total += solveEvenPartition(combos[i]);
        total *= 2;
    } else {
        vector<u64> combos;
        u64 centerCnt = 0;
        for (int w = 0; w < M; w++) {
            combos.clear();
            genCombos(0, M, 0, combos);
            u64 sub = 0;
            for (size_t i = 0; i < combos.size(); i++) {
                if (combos[i] & (1ull << w)) continue;
                sub += solveOddPartition(w, combos[i]);
            }
            total += sub;
        }
        total *= 2;
        combos.clear();
        genCombos(0, M, 0, combos);
        for (size_t i = 0; i < combos.size(); i++) {
            if (combos[i] & (1ull << M)) continue;
            centerCnt += solveOddPartition(M, combos[i]);
        }
        total += centerCnt;
    }

    auto t1 = chrono::steady_clock::now();
    double sec = chrono::duration<double>(t1 - t0).count();
    double skipPct = g_blk ? 100.0 * (double)g_blkSkip / (double)g_blk : 0.0;
    printf("RESULT n=%d count=%llu time=%.3f checks=%llu scan=%llu sumL=%llu blocks=%llu supers=%llu blkSkip=%llu(%.1f%%) DCB=%d DCS=%d\n",
           N, (unsigned long long)total, sec,
           (unsigned long long)g_checks, (unsigned long long)g_scan,
           (unsigned long long)g_sumL,
           (unsigned long long)zblk.size(), (unsigned long long)zsup.size(),
           (unsigned long long)g_blkSkip, skipPct, dcBlock, dcSuper);
    printf("  phases: dfsDown=%.2f collectUp=%.2f buildZone=%.2f join=%.2f\n",
           g_tDown, g_tUp, g_tZone, g_tJoin);
    return 0;
}
