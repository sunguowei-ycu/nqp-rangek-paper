// ============================================================
// verify_naive_par.cpp —— k=3 朴素回溯的「预放置 + 多线程」并行实验
//
// 判定逻辑逐行照抄 verify_naive.cpp（第二套算法）：
//   逐行回溯 + 列/对角位掩码 + 最近 K 行窗口剪枝
//   无分治、无列集预枚举、无约化、无 join 表、无重复子树复用
// 唯一新增：把前 PRE 行的合法前缀枚举成独立任务，
//   多线程各领一个任务，从 row=PRE 继续原本的 vanilla DFS。
//   => 纯并行切分（embarrassingly parallel），不是 L3 框架。
//
// 冲突定义（range-k）：两皇后 (r,c),(r',c')，
//   d=|r-r'|, Δ=|c-c'|：冲突 ⇔ (Δ=d) ∨ (d≤k ∧ Δ≤k)
//
// 用法: PRE=<d> RANGE=<k> ./verify_naive_par <n> <threads>
// 编译: clang++ -O3 -std=c++17 -march=native -pthread -o verify_naive_par verify_naive_par.cpp
//
// 输出 PAR 行: count / tasks / 墙钟 / 前缀枚举耗时
// 输出 BAL 行: 线程耗时 max,min,avg / 单任务贡献 max,avg / 长尾指标
// ============================================================
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <vector>
#include <thread>
#include <atomic>
#include <chrono>
#include <algorithm>
typedef uint64_t u64;
typedef uint32_t u32;

static int N, K, PRE, NTHREAD;
static u32 WK[5][32];   // WK[j][c] = {c-j .. c+j} 内的列；查表掩码，与 bit_backtrack 同实现质量

struct Task {
    u32 usedCol;
    u64 diagL, diagR;
    int pos[8];              // 前 PRE 行每行的列；PRE<=8
};
static std::vector<Task> gTasks;
static std::vector<u64> gContrib;   // 每个任务的解数贡献（用于长尾诊断）
static std::atomic<u64> gNext{0};
static std::vector<double> gThreadSec;
static std::vector<u64> gThreadCnt;

// ---- 窗口禁区：查表掩码（与 bit_backtrack / 本文框架同实现质量）----
// 原实现对最近 K 行双层循环现场重建窗口；此处改为预算 WK[K][c]，逐行查表按位或。
// 语义完全相同：row 行禁列 = 最近 K 行各自 {c-K .. c+K} 的并集。
static inline u32 windowMask(int row, const int *colpos)
{
    u32 win = 0;
    if (K >= 2) {
        int lo = row - K; if (lo < 0) lo = 0;
        for (int r = row - 1; r >= lo; r--)
            win |= WK[K][colpos[r]];
    }
    return win;
}

// ---- 阶段 1：枚举前 PRE 行，生成任务 ----
static void genPrefix(int row, u32 usedCol, u64 diagL, u64 diagR, int *colpos)
{
    if (row == PRE) {
        Task t; t.usedCol = usedCol; t.diagL = diagL; t.diagR = diagR;
        for (int i = 0; i < PRE && i < 8; i++) t.pos[i] = colpos[i];
        gTasks.push_back(t);
        return;
    }
    u32 win = windowMask(row, colpos);
    u32 avail = (((1u << N) - 1) & ~usedCol) & ~win;
    while (avail) {
        u32 bit = avail & (~avail + 1); avail ^= bit;
        int c = __builtin_ctz(bit);
        u64 dl = 1ull << (row - c + N - 1);
        u64 dr = 1ull << (row + c);
        if ((diagL & dl) || (diagR & dr)) continue;
        colpos[row] = c;
        genPrefix(row + 1, usedCol | bit, diagL | dl, diagR | dr, colpos);
    }
}

// ---- 阶段 2：从某个前缀继续 vanilla DFS（与 verify_naive.cpp 的 dfs 同构）----
static u64 dfsFrom(int row, u32 usedCol, u64 diagL, u64 diagR, int *colpos)
{
    if (row == N) return 1;
    u32 win = windowMask(row, colpos);
    u32 avail = (((1u << N) - 1) & ~usedCol) & ~win;
    u64 acc = 0;
    while (avail) {
        u32 bit = avail & (~avail + 1); avail ^= bit;
        int c = __builtin_ctz(bit);
        u64 dl = 1ull << (row - c + N - 1);
        u64 dr = 1ull << (row + c);
        if ((diagL & dl) || (diagR & dr)) continue;
        colpos[row] = c;
        acc += dfsFrom(row + 1, usedCol | bit, diagL | dl, diagR | dr, colpos);
    }
    return acc;
}

static void worker(int tid)
{
    int colpos[40];
    u64 myCnt = 0;
    auto t0 = std::chrono::steady_clock::now();
    while (true) {
        u64 idx = gNext.fetch_add(1, std::memory_order_relaxed);
        if (idx >= gTasks.size()) break;
        const Task &t = gTasks[(size_t)idx];
        colpos[0] = 0;
        for (int i = 0; i < PRE && i < 8; i++) colpos[i] = t.pos[i];
        u64 sub = dfsFrom(PRE, t.usedCol, t.diagL, t.diagR, colpos);
        gContrib[(size_t)idx] = sub;
        myCnt += sub;
    }
    auto t1 = std::chrono::steady_clock::now();
    gThreadSec[tid] = std::chrono::duration<double>(t1 - t0).count();
    gThreadCnt[tid] = myCnt;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: PRE=d RANGE=k %s <n> <threads>\n", argv[0]);
        return 1;
    }
    N = atoi(argv[1]);
    K = getenv("RANGE") ? atoi(getenv("RANGE")) : 3;
    PRE = getenv("PRE") ? atoi(getenv("PRE")) : 3;
    NTHREAD = (argc >= 3) ? atoi(argv[2]) : (int)std::thread::hardware_concurrency();
    if (K < 1) K = 1; if (K > 4) K = 4;
    if (N < 1 || N > 30) { fprintf(stderr, "n must be [1,30]\n"); return 1; }
    if (PRE < 1) PRE = 1;
    if (PRE > 8) PRE = 8;
    if (PRE > N) PRE = N;
    if (NTHREAD < 1) NTHREAD = 1;

    // 预算窗口掩码表：WK[j][c] = 列 c 及其左右 j 列内的所有列（含越界裁剪）
    for (int j = 1; j <= 4; j++)
        for (int c = 0; c < N; c++) {
            u32 m = 0;
            for (int d = -j; d <= j; d++) { int t = c + d; if (t >= 0 && t < N) m |= (1u << t); }
            WK[j][c] = m;
        }

    auto wall0 = std::chrono::steady_clock::now();

    // 阶段 1：枚举前缀任务
    auto gen0 = std::chrono::steady_clock::now();
    int colpos[40] = {0};
    genPrefix(0, 0, 0, 0, colpos);
    auto gen1 = std::chrono::steady_clock::now();
    double genSec = std::chrono::duration<double>(gen1 - gen0).count();
    size_t ntask = gTasks.size();
    gContrib.assign(ntask, 0);

    // 阶段 2：多线程求解
    auto solve0 = std::chrono::steady_clock::now();
    gThreadSec.assign(NTHREAD, 0.0);
    gThreadCnt.assign(NTHREAD, 0);
    std::vector<std::thread> pool;
    for (int i = 0; i < NTHREAD; i++) pool.emplace_back(worker, i);
    for (auto &th : pool) th.join();
    auto solve1 = std::chrono::steady_clock::now();
    double solveSec = std::chrono::duration<double>(solve1 - solve0).count();
    auto wall1 = std::chrono::steady_clock::now();
    double wallSec = std::chrono::duration<double>(wall1 - wall0).count();

    u64 total = 0;
    for (u64 v : gThreadCnt) total += v;

    // 负载均衡诊断
    double tmax = 0, tmin = 1e30, tsum = 0;
    for (double v : gThreadSec) { if (v > tmax) tmax = v; if (v < tmin) tmin = v; tsum += v; }
    u64 cmax = 0, csum = 0;
    for (u64 v : gContrib) { if (v > cmax) cmax = v; csum += v; }
    double cavg = ntask ? (double)csum / ntask : 0.0;

    printf("PAR n=%d k=%d pre=%d threads=%d count=%llu tasks=%zu "
           "genSec=%.4f solveSec=%.3f wallSec=%.3f\n",
           N, K, PRE, NTHREAD, (unsigned long long)total, ntask,
           genSec, solveSec, wallSec);
    printf("BAL threadMax=%.3f threadMin=%.3f threadAvg=%.3f  "
           "contribMax=%llu contribAvg=%.1f  tailRatio=%.2f\n",
           tmax, tmin, tsum / NTHREAD, (unsigned long long)cmax, cavg,
           cavg > 0 ? (double)cmax / cavg : 0.0);
    return 0;
}
