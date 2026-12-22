# Makefile — NQP2026重写（论文复现所需程序，见论文附录"程序与论文的对应"表）
# 用法:  make          编译主程序
#        make tools    编译 tools/ 下的演示与统计程序
#        make clean    清除可执行文件（源码不受影响）

CXX      = clang++
CXXFLAGS = -O3 -std=c++17

MAIN  = nqp_classic nqp_backtrack nqp_backtrack_parallel \
        nqp_seeded_parallel nqp_parallel_static \
        nqp_fenzhi_ztree nqp_fenzhi_ztree_parallel \
        nqp_fenzhi_ztree_parallel_stats nqp_reback
TOOLS = n8_demo tab1_n16 orbit_stat bucket_count

all: $(MAIN)

%: %.cpp
	$(CXX) $(CXXFLAGS) -pthread -o $@ $<

tools:
	cd tools && for t in $(TOOLS); do $(CXX) $(CXXFLAGS) -pthread -o $$t $$t.cpp; done

clean:
	rm -f $(MAIN)
	cd tools && rm -f $(TOOLS)
