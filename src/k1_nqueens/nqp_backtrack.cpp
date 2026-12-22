// ============================================================
// nqp_backtrack.cpp  —  对比基线：位运算回溯法（计数全部解）
// 对应论文中的"回溯法"基线（2013 对称回溯的现代位运算版本，
// 与 Jeff Somers 的经典实现同思路）。
// 利用左右镜像对称性：首行皇后只放前一半列，结果乘 2。
// 编译: clang++ -O2 -std=c++17 -o nqp_backtrack nqp_backtrack.cpp
// 运行: ./nqp_backtrack <n>      (4 <= n <= 24)
// 输出: RESULT n=.. count=.. time=.. nodes=..
// ============================================================
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <chrono>
using namespace std;
typedef uint64_t u64;

static int N;
static int FULLMASK;          // (1<<N)-1
static u64 g_nodes;           // 搜索节点数（尝试放置的次数）

// 从第 0 行放在 firstCol 开始，回溯计数所有解
static void bt(int row, int colMask, int ld, int rd, u64 &cnt)
{
    if (row == N) { cnt++; return; }
    int avail = FULLMASK & ~(colMask | ld | rd);
    while (avail) {
        int bit = avail & (-avail);
        avail ^= bit;
        g_nodes++;
        bt(row + 1, colMask | bit, (ld | bit) << 1, ((rd | bit) >> 1), cnt);
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s <n>  (4<=n<=24)\n", argv[0]); return 1; }
    N = atoi(argv[1]);
    if (N < 4 || N > 24) { fprintf(stderr, "n must be in [4,24]\n"); return 1; }
    FULLMASK = (1 << N) - 1;

    auto t0 = chrono::steady_clock::now();
    u64 total = 0;
    g_nodes = 0;                          // 注意: 必须在循环外清零, 否则只统计最后一个分支
    int half = N / 2;                     // 偶数: 列 0..half-1；奇数: 列 0..half-1 加中心列 half
    for (int c = 0; c < half; c++) {
        u64 cnt = 0;
        bt(1, 1 << c, (1 << c) << 1, (1 << c) >> 1, cnt);
        total += 2 * cnt;                 // 镜像对称 ×2
    }
    if (N & 1) {                          // 奇数中心列，自镜像，不乘 2
        int c = half;
        u64 cnt = 0;
        bt(1, 1 << c, (1 << c) << 1, (1 << c) >> 1, cnt);
        total += cnt;
    }
    auto t1 = chrono::steady_clock::now();
    double sec = chrono::duration<double>(t1 - t0).count();
    printf("RESULT n=%d count=%llu time=%.3f nodes=%llu\n",
           N, (unsigned long long)total, sec, (unsigned long long)g_nodes);
    return 0;
}
