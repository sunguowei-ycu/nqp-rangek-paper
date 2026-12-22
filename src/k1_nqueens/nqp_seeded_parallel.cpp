// ============================================================
// nqp_seeded_parallel.cpp — 方案B'实现：种子化续搜 + 细粒度任务并行
//
// 结构: 取任务 → 续搜到底 → 累加; 无拼接、无配对核对、无布局存储。
//   模式 prefix: 任务 = 前 k 行的全部合法放置(零节点开销, 定理保证)
//   模式 colset: 任务 = 上半列组合 S(即论文的列二分, 节点开销 +5%~9%)
//
// 关键点:
//   1) 切行处不需要"种子转换" —— 上半传下来的 (colMask,ld,rd) 就是边界约束本身;
//   2) 奇偶同构 —— 奇数 n 的中间行只是第二段的第一行, 不需要特例算法;
//   3) 对称性 —— 首行固定在左半列(偶数 x2; 奇数中心列 x1)。
//
// 编译: clang++ -O3 -std=c++17 -o nqp_seeded_parallel nqp_seeded_parallel.cpp
// 运行: ./nqp_seeded_parallel <n> [threads] [prefix|colset] [k]
// 输出: RESULT n=.. count=.. time=.. nodes=.. tasks=.. mode=.. threads=..
// ============================================================
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <chrono>
#include <thread>
#include <vector>
#include <atomic>
using namespace std;
typedef uint64_t u64;
typedef uint32_t u32;

static int N, M;                 // M = n/2 (下取整), 切行
static u32 FULL;

struct Task {
    u32 colMask, ld, rd;         // 起始行处的状态
    u32 allowed;                 // colset: 上半列集 S; prefix: FULL
    int row;                     // 起始行
    int split;                   // row < split 时用 allowed, 否则用 FULL
    int weight;                  // 对称权重 1 或 2
};

static vector<Task> tasks;

// ---------- 核心: 续搜(两段式, 热路径不带分支、不传 Task) ----------
// 下半段: 与经典位运算回溯的内层完全一致
static void runRest(int row, u32 colMask, u32 ld, u32 rd, u64 &cnt, u64 &nodes)
{
    if (row == N) { cnt++; return; }
    u32 avail = FULL & ~(colMask | ld | rd);
    while (avail) {
        u32 bit = avail & (0u - avail); avail ^= bit;
        nodes++;
        runRest(row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1, cnt, nodes);
    }
}

// 上半段: 到切行即转 runRest(colset 模式才用; prefix 模式 split==row, 直接进 runRest)
static void runUpper(const Task &t, int row, u32 colMask, u32 ld, u32 rd, u64 &cnt, u64 &nodes)
{
    if (row >= t.split) { runRest(row, colMask, ld, rd, cnt, nodes); return; }
    u32 avail = t.allowed & ~(colMask | ld | rd);
    while (avail) {
        u32 bit = avail & (0u - avail); avail ^= bit;
        nodes++;
        runUpper(t, row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1, cnt, nodes);
    }
}

// ---------- 任务生成: prefix 模式 ----------
static int g_k;                  // 预放置行数
static int symHalf()             // 首行可选列: [0, symN)
{
    return (N & 1) ? (N / 2 + 1) : (N / 2);
}
static int symWeight(int c0)
{
    return ((N & 1) && c0 == N / 2) ? 1 : 2;
}

static void genPrefix(int row, u32 colMask, u32 ld, u32 rd, int weight)
{
    if (row == g_k) {
        tasks.push_back({colMask, ld, rd, FULL, g_k, g_k, weight});
        return;
    }
    if (row == 0) {
        for (int c = 0; c < symHalf(); c++) {
            u32 b = 1u << c;
            genPrefix(1, b, b << 1, b >> 1, symWeight(c));
        }
        return;
    }
    u32 avail = FULL & ~(colMask | ld | rd);
    while (avail) {
        u32 bit = avail & (0u - avail); avail ^= bit;
        genPrefix(row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1, weight);
    }
}

// ---------- 任务生成: colset 模式 ----------
// 枚举 |S| = M 的全部列集; 对每个 S 与 c0 ∈ S ∩ 左半, 生成一个任务(首行=c0)
static u32 g_buf[32];
static void genCombos(int start, int need, u32 cur)
{
    if (need == 0) {
        for (int c0 = 0; c0 < symHalf(); c0++) {
            if (!((cur >> c0) & 1)) continue;
            u32 b = 1u << c0;
            tasks.push_back({b, b << 1, b >> 1, cur, 1, M, symWeight(c0)});
        }
        return;
    }
    if (N - start < need) return;
    for (int c = start; c <= N - need; c++) genCombos(c + 1, need - 1, cur | (1u << c));
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <n> [threads] [prefix|colset] [k]\n", argv[0]);
        return 1;
    }
    N = atoi(argv[1]);
    if (N < 4 || N > 26) { fprintf(stderr, "n must be in [4,26]\n"); return 1; }
    unsigned hw = thread::hardware_concurrency();
    int T = (argc > 2) ? atoi(argv[2]) : (int)hw;
    if (T < 1) T = 1;
    const char *mode = (argc > 3) ? argv[3] : "prefix";
    g_k = (argc > 4) ? atoi(argv[4]) : 3;
    if (g_k < 1) g_k = 1;
    if (g_k > N) g_k = N;

    M = N / 2;
    FULL = (N >= 32) ? 0xFFFFFFFFu : ((1u << N) - 1);

    bool colset = (strcmp(mode, "colset") == 0);
    if (!colset && strcmp(mode, "prefix") != 0) { fprintf(stderr, "mode: prefix|colset\n"); return 1; }

    if (colset) genCombos(0, M, 0u);
    else        genPrefix(0, 0, 0, 0, 1);

    // ---------- 动态调度 ----------
    atomic<size_t> idx(0);
    atomic<u64> totCnt(0), totNodes(0);
    auto t0 = chrono::steady_clock::now();
    vector<thread> ths;
    for (int t = 0; t < T; t++) {
        ths.emplace_back([&]() {
            u64 cnt = 0, nodes = 0;
            size_t i;
            while ((i = idx.fetch_add(1, memory_order_relaxed)) < tasks.size()) {
                const Task &tk = tasks[i];
                u64 c = 0, nd = 0;
                runUpper(tk, tk.row, tk.colMask, tk.ld, tk.rd, c, nd);
                cnt += c * (u64)tk.weight;
                nodes += nd;
            }
            totCnt.fetch_add(cnt, memory_order_relaxed);
            totNodes.fetch_add(nodes, memory_order_relaxed);
        });
    }
    for (auto &t : ths) t.join();
    auto t1 = chrono::steady_clock::now();

    printf("RESULT n=%d count=%llu time=%.3f nodes=%llu tasks=%zu mode=%s threads=%d\n",
           N, (unsigned long long)totCnt.load(), chrono::duration<double>(t1 - t0).count(),
           (unsigned long long)totNodes.load(), tasks.size(), mode, T);
    return 0;
}
