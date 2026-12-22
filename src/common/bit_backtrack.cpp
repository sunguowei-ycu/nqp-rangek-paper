// 与 nqp_backtrack.cpp 同实现质量的 range-k 位运算回溯基线（单线程）
// 对称性：仅首行前半列 x2（奇数阶另加中心列 x1），与 nqp_backtrack 完全一致
// 窗口剪枝：最近 k 行用查表掩码 WK[c] 做位或（不做逐行逐列嵌套循环）
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <chrono>
using namespace std;
typedef uint64_t u64;
typedef uint32_t u32;

static int N, FULLMASK;
static u32 WK2[32], WK3[32];
static int colpos[32];
static u64 g_nodes;

template<int KK>
static inline void bt(int row, int colMask, int ld, int rd, u64 &cnt)
{
    if (row == N) { cnt++; return; }
    u32 win = 0;
    if (KK == 2) {
        if (row >= 1) win |= WK2[colpos[row - 1]];
        if (row >= 2) win |= WK2[colpos[row - 2]];
    } else if (KK == 3) {
        if (row >= 1) win |= WK3[colpos[row - 1]];
        if (row >= 2) win |= WK3[colpos[row - 2]];
        if (row >= 3) win |= WK3[colpos[row - 3]];
    }
    u32 avail = (u32)FULLMASK & ~((u32)colMask | (u32)ld | (u32)rd | win);
    while (avail) {
        u32 bit = avail & (~avail + 1); avail ^= bit;
        int c = __builtin_ctz(bit);
        g_nodes++;
        colpos[row] = c;
        bt<KK>(row + 1, colMask | (int)bit, (ld | (int)bit) << 1, ((rd | (int)bit) >> 1), cnt);
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: RANGE=k %s <n>\n", argv[0]); return 1; }
    N = atoi(argv[1]);
    int K = getenv("RANGE") ? atoi(getenv("RANGE")) : 1;
    if (K < 1) K = 1; if (K > 3) K = 3;
    if (N < 4 || N > 26) { fprintf(stderr, "n must be in [4,26]\n"); return 1; }
    FULLMASK = (int)((1u << N) - 1);
    for (int c = 0; c < N; c++) {
        u32 m2 = 0, m3 = 0;
        for (int d = -2; d <= 2; d++) { int t = c + d; if (t >= 0 && t < N) m2 |= 1u << t; }
        for (int d = -3; d <= 3; d++) { int t = c + d; if (t >= 0 && t < N) m3 |= 1u << t; }
        WK2[c] = m2; WK3[c] = m3;
    }
    auto t0 = chrono::steady_clock::now();
    u64 total = 0;
    g_nodes = 0;
    int half = N / 2;
    for (int c = 0; c < half; c++) {
        u64 cnt = 0;
        colpos[0] = c;
        if (K == 1) bt<1>(1, 1 << c, (1 << c) << 1, (1 << c) >> 1, cnt);
        else if (K == 2) bt<2>(1, 1 << c, (1 << c) << 1, (1 << c) >> 1, cnt);
        else bt<3>(1, 1 << c, (1 << c) << 1, (1 << c) >> 1, cnt);
        total += 2 * cnt;
    }
    if (N & 1) {
        int c = half;
        u64 cnt = 0;
        colpos[0] = c;
        if (K == 1) bt<1>(1, 1 << c, (1 << c) << 1, (1 << c) >> 1, cnt);
        else if (K == 2) bt<2>(1, 1 << c, (1 << c) << 1, (1 << c) >> 1, cnt);
        else bt<3>(1, 1 << c, (1 << c) << 1, (1 << c) >> 1, cnt);
        total += cnt;
    }
    auto t1 = chrono::steady_clock::now();
    double sec = chrono::duration<double>(t1 - t0).count();
    printf("BITBT n=%d k=%d count=%llu time=%.3f nodes=%llu\n",
           N, K, (unsigned long long)total, sec, (unsigned long long)g_nodes);
    return 0;
}
