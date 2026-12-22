// ============================================================
// nqp_backtrack_parallel.cpp — 并行对比基线: 预放置 + 回溯
//
// 对应论文注2所述的经典并行分解(Kise/Preußer/Yao 的做法):
// 预放置第 1 行皇后(按列分解子任务), 每个子任务用位运算回溯法
// 独立计数, 多线程并行。这是与论文分治法最直接的并行对手。
//
// 编译: clang++ -O2 -std=c++17 -o nqp_backtrack_parallel nqp_backtrack_parallel.cpp
// 运行: ./nqp_backtrack_parallel <n> [线程数]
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

static int N, FULLMASK;

static void bt(int row, int colMask, int ld, int rd, u64 &cnt)
{
    if (row == N) { cnt++; return; }
    int avail = FULLMASK & ~(colMask | ld | rd);
    while (avail) {
        int bit = avail & (-avail); avail ^= bit;
        bt(row + 1, colMask | bit, (ld | bit) << 1, (rd | bit) >> 1, cnt);
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s <n> [threads]\n", argv[0]); return 1; }
    N = atoi(argv[1]);
    if (N < 4 || N > 24) { fprintf(stderr, "n must be in [4,24]\n"); return 1; }
    FULLMASK = (1 << N) - 1;
    unsigned hw = thread::hardware_concurrency();
    int nthreads = (argc >= 3) ? atoi(argv[2]) : (int)hw;
    if (nthreads < 1) nthreads = 1;

    // 任务 = 首行列, 权重: 镜像对称 ×2; 奇数中心列 ×1
    int half = N / 2;
    vector<int> firstCols;
    vector<int> weight;
    for (int c = 0; c < half; c++) { firstCols.push_back(c); weight.push_back(2); }
    if (N & 1) { firstCols.push_back(half); weight.push_back(1); }

    auto t0 = chrono::steady_clock::now();
    atomic<size_t> next(0);
    vector<u64> part(firstCols.size(), 0);
    vector<thread> pool;
    for (int t = 0; t < nthreads; t++) {
        pool.emplace_back([&]() {
            for (;;) {
                size_t i = next.fetch_add(1);
                if (i >= firstCols.size()) break;
                u64 cnt = 0;
                int c = firstCols[i];
                bt(1, 1 << c, (1 << c) << 1, (1 << c) >> 1, cnt);
                part[i] = cnt * (u64)weight[i];
            }
        });
    }
    for (auto &th : pool) th.join();
    u64 total = 0;
    for (u64 v : part) total += v;

    auto t1 = chrono::steady_clock::now();
    double sec = chrono::duration<double>(t1 - t0).count();
    printf("RESULT n=%d count=%llu time=%.3f threads=%d tasks=%zu\n",
           N, (unsigned long long)total, sec, nthreads, firstCols.size());
    return 0;
}
