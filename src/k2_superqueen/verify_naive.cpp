// ============================================================
// verify_naive.cpp —— range-k 计数的独立校验程序（第二套算法）
//
// 与主程序 nqp_range_center.cpp 完全不同：
//   主程序：行二分 + 下半列集预枚举 + 对角掩码 join + G4 约化
//   本程序：逐行回溯（每行一个皇后）+ 列/对角位掩码 + 最近 k 行窗口剪枝
//   无分治、无列集预枚举、无约化、无 join 表
//
// 冲突定义（range-k）：两皇后 (r,c),(r',c')，
//   d=|r-r'|, Δ=|c-c'|：冲突 ⇔ (Δ=d) ∨ (d≤k ∧ Δ≤k)
//   逐行放置时新行 row 与历史行 r'<row 的 d=row-r'>0：
//   对角冲突 ⇔ Δ=d；窗口冲突 ⇔ (d≤k ∧ Δ≤k)
//
// 用法: RANGE=k ./verify_naive <n> [threads-ignored]
// 编译: clang++ -O3 -std=c++17 -march=native -o verify_naive verify_naive.cpp
// ============================================================
#include <cstdio>
#include <cstdlib>
#include <cstdint>
typedef uint64_t u64;
typedef uint32_t u32;

static int N, K;
static u64 total;
static int colpos[40];

static inline void dfs(int row, u32 usedCol, u64 diagL, u64 diagR)
{
    if (row == N) { total++; return; }
    // 窗口剪枝：最近 K 行的列，各禁 [c-K, c+K]
    u32 win = 0;
    if (K >= 2) {
        int lo = row - K; if (lo < 0) lo = 0;
        for (int r = row - 1; r >= lo; r--) {
            int cc = colpos[r];
            for (int d = -K; d <= K; d++) {
                int t = cc + d;
                if (t >= 0 && t < N) win |= (1u << t);
            }
        }
    }
    u32 avail = (((1u << N) - 1) & ~usedCol) & ~win;
    while (avail) {
        u32 bit = avail & (~avail + 1); avail ^= bit;
        int c = __builtin_ctz(bit);
        u64 dl = 1ull << (row - c + N - 1);
        u64 dr = 1ull << (row + c);
        if ((diagL & dl) || (diagR & dr)) continue;
        colpos[row] = c;
        dfs(row + 1, usedCol | bit, diagL | dl, diagR | dr);
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: RANGE=k %s <n>\n", argv[0]); return 1; }
    N = atoi(argv[1]);
    K = getenv("RANGE") ? atoi(getenv("RANGE")) : 1;
    if (K < 1) K = 1; if (K > 4) K = 4;
    if (N < 1 || N > 30) { fprintf(stderr, "n must be [1,30]\n"); return 1; }
    total = 0;
    dfs(0, 0, 0, 0);
    printf("NAIVE n=%d k=%d count=%llu\n", N, K, (unsigned long long)total);
    return 0;
}
