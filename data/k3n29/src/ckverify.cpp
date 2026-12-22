// ckverify.cpp —— 独立的 ck 校验器，64 位文件偏移，不依赖生产代码、不改任何文件
//
// 用途：生产版里的 doVerify 用 `long ftell()`，在 Windows 上 long 只有 32 位，
//       文件超过 2 GB 时 ftell 返回 -1，于是 records 被算成 0，打印一个假的
//       "records=0 ... OK-PARTIAL"。本工具用 _ftelli64 / ftello，可正确校验任意大小的 ck。
//
// 编译（Windows，服务器，先跑 vcvars64）：
//   cl /nologo /O2 /EHsc /std:c++17 /utf-8 /Fe:ckverify.exe ckverify.cpp
// 编译（Linux 自测）：
//   g++ -O3 -std=c++17 -o ckverify ckverify.cpp
//
// 用法：
//   ckverify <ck.dat 路径>          边车按 "<路径>.idx" 自动找
//   ckverify verify <ck.dat 路径>   兼容生产版的子命令写法
//
// 退出码：0 通过 / 2 打不开或头/边车有误 / 3 短读或校验和不符 / 4 重复·越界·块号错乱

#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <sys/types.h>

typedef uint64_t u64;
static const int CK_HDR = 8;

static long long ftell64(FILE *f) {
#if defined(_WIN32)
    return _ftelli64(f);
#else
    return (long long)ftello(f);
#endif
}
static int fseek64(FILE *f, long long off, int whence) {
#if defined(_WIN32)
    return _fseeki64(f, off, whence);
#else
    return fseeko(f, (off_t)off, whence);
#endif
}

static bool rdHeader(FILE *f, u64 *h) {
    if (fread(h, 8, CK_HDR, f) != (size_t)CK_HDR) return false;
    char magic[9];
    memcpy(magic, h, 8);
    magic[8] = 0;
    return strcmp(magic, "NQPCK002") == 0;
}

int main(int argc, char **argv) {
    const char *path = nullptr;
    if (argc >= 3 && strcmp(argv[1], "verify") == 0) path = argv[2];
    else if (argc >= 2) path = argv[1];
    if (!path) { printf("用法: ckverify [verify] <ck.dat>\n"); return 2; }

    FILE *f = fopen(path, "rb");
    if (!f) { printf("VERIFY result=FAIL reason=open\n"); return 2; }
    u64 h[CK_HDR];
    if (!rdHeader(f, h)) { printf("VERIFY result=FAIL reason=header\n"); fclose(f); return 2; }

    fseek64(f, 0, SEEK_END);
    long long fsz = ftell64(f);
    fclose(f);
    u64 nt = h[3], cfl = h[6];

    printf("VERIFY file=%s n=%llu k=%llu ntasks=%llu dcb=%llu dcs=%llu ckflush=%llu\n",
           path, (unsigned long long)h[1], (unsigned long long)h[2], (unsigned long long)h[3],
           (unsigned long long)h[4], (unsigned long long)h[5], (unsigned long long)h[6]);
    if (fsz < 0) { printf("VERIFY result=FAIL reason=size-overflow\n"); return 2; }

    // 边车：流式读三元组，块号必须严格递增
    std::string sp = std::string(path) + ".idx";
    FILE *sf = fopen(sp.c_str(), "rb");
    if (!sf) { printf("VERIFY result=FAIL reason=no-sidecar\n"); return 2; }
    struct Tri { u64 bidx, cnt, xr, sm; };
    std::vector<Tri> tri;
    { u64 e[3];
      while (fread(e, 8, 3, sf) == 3) {
          Tri t; t.bidx = e[0] & 0xFFFFFFFFull;
          t.cnt = (e[0] >> 32); if (t.cnt == 0) t.cnt = cfl;
          t.xr = e[1]; t.sm = e[2];
          tri.push_back(t);
      } }
    fclose(sf);
    size_t nb = tri.size();

    const long long body = fsz - (long long)(CK_HDR * 8);
    size_t mAll = (body > 0) ? (size_t)(body / 16) : 0;

    f = fopen(path, "rb");
    if (!f) { printf("VERIFY result=FAIL reason=open\n"); return 2; }
    fseek64(f, (long long)(CK_HDR * 8), 0);

    std::vector<u64> buf((size_t)cfl * 2);
    std::vector<unsigned char> seen((size_t)((nt + 7) / 8), 0);
    u64 total = 0; size_t verified = 0, dup = 0, oor = 0, badBlk = 0;

    for (size_t ei = 0; ei < nb; ei++) {
        const Tri &t = tri[ei];
        if (t.bidx != (u64)ei || t.cnt > cfl) { ++badBlk; continue; }
        if (verified + (size_t)t.cnt > mAll) break;      // 记录不够覆盖这一块
        size_t got = fread(buf.data(), 8, (size_t)t.cnt * 2, f);
        if (got != (size_t)t.cnt * 2) { printf("VERIFY result=FAIL reason=short-read block=%zu\n", ei); fclose(f); return 3; }
        u64 xr = 0, sm = 0;
        for (size_t i = 0; i < (size_t)t.cnt; i++) {
            u64 idx = buf[2*i], c = buf[2*i+1];
            xr ^= idx; sm += c;
            if (idx >= nt) { ++oor; continue; }
            size_t p = (size_t)(idx >> 3); unsigned char bm = (unsigned char)(1u << (idx & 7));
            if (seen[p] & bm) ++dup; else seen[p] |= bm;
        }
        if (t.xr != xr || t.sm != sm) {
            printf("VERIFY result=FAIL reason=checksum block=%zu xor=%llu/%llu sum=%llu/%llu\n",
                   ei, (unsigned long long)t.xr, (unsigned long long)xr,
                   (unsigned long long)t.sm, (unsigned long long)sm);
            fclose(f); return 3;
        }
        total += sm; verified += (size_t)t.cnt;
    }
    fclose(f);

    size_t done = 0;
    for (size_t i = 0; i < (size_t)nt; i++) if (seen[i >> 3] & (1u << (i & 7))) ++done;

    printf("VERIFY records=%zu trusted=%zu blocks=%zu done=%zu dup=%zu oor=%zu badblk=%zu sum=%llu unverified=%zu\n",
           mAll, verified, nb, done, dup, oor, badBlk, (unsigned long long)total,
           mAll > verified ? mAll - verified : 0);
    printf("VERIFY filesize=%lld bytes (64 + 16*records + tail=%lld)\n",
           fsz, fsz - (long long)(CK_HDR * 8) - (long long)mAll * 16);

    if (dup || oor || badBlk) { printf("VERIFY result=FAIL reason=dup-oor-or-badblk\n"); return 4; }
    if (mAll == 0) { printf("VERIFY result=FAIL reason=no-records\n"); return 3; }
    printf("VERIFY result=%s\n", done == (size_t)nt ? "OK-COMPLETE" : "OK-PARTIAL");
    return 0;
}
