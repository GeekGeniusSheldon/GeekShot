// Captured mirror regions keep their bytes when adjacent runs are combined (vk_memory.cpp append_capture_copy, cut):
// exact merges, gaps, overlaps, overflow and grouping by buffer.
#include "check.h"
#include "std_all.h"
struct VkBufferCopy { uint64_t srcOffset, dstOffset, size; };
#include "cut/append_capture_copy.inc"
static void expect_separate(VkBufferCopy a, VkBufferCopy b) {
    std::vector<VkBufferCopy> v; append_capture_copy(v,a); append_capture_copy(v,b); CHECK((v.size()==2));
}
TEST_CASE("adjacent capture runs merged, keeping every byte") {
    std::vector<VkBufferCopy> v;
    append_capture_copy(v,{16,32,4}); append_capture_copy(v,{20,36,8});
    CHECK((v.size()==1 && v[0].srcOffset==16 && v[0].dstOffset==32 && v[0].size==12));
    expect_separate({0,0,4},{5,4,4}); expect_separate({0,0,4},{4,5,4});
    expect_separate({0,0,4},{2,2,4}); expect_separate({4,4,4},{0,0,4});
    expect_separate({0,0,0},{0,0,4}); expect_separate({0,0,4},{4,4,0});
    expect_separate({UINT64_MAX-1,0,2},{0,2,4});
    expect_separate({0,UINT64_MAX-1,2},{2,0,4});
    expect_separate({0,0,8},{8,8,UINT64_MAX-7});
    expect_separate({UINT64_MAX-10,0,5},{UINT64_MAX-5,5,10});
    expect_separate({0,UINT64_MAX-10,5},{5,UINT64_MAX-5,10});
    // Two independent capture buffers with partial edges and gaps. Interleave the
    // input and include real adjacent runs, with disjoint destination ranges.
    std::vector<uint8_t> src[2]={std::vector<uint8_t>(65536),std::vector<uint8_t>(65536)};
    for (unsigned b=0;b<2;b++) for (unsigned i=0;i<src[b].size();i++) src[b][i]=(uint8_t)(i*31+b*53);
    std::vector<uint8_t> original(65536,0x7d), combined=original;
    std::map<int,std::vector<VkBufferCopy>> baseline, optimized;
    const std::vector<std::pair<int,VkBufferCopy>> input={
        {0,{3,101,7}}, {1,{100,1000,5}}, {0,{10,108,9}},
        {1,{105,1005,11}}, {0,{30,150,4}}, {1,{200,1100,3}},
        {0,{34,154,2}}, {1,{203,1103,1}}, {0,{60,180,5}}
    };
    for (const auto& [buffer,r]:input) {
        baseline[buffer].push_back(r); append_capture_copy(optimized[buffer],r);
    }
    CHECK((baseline[0].size()==5 && optimized[0].size()==3));
    CHECK((baseline[1].size()==4 && optimized[1].size()==2));
    for (const auto& [b,rs]:baseline) for(const auto& r:rs)
        std::copy_n(src[b].begin()+r.srcOffset,(size_t)r.size,original.begin()+r.dstOffset);
    for (const auto& [b,rs]:optimized) for(const auto& r:rs)
        std::copy_n(src[b].begin()+r.srcOffset,(size_t)r.size,combined.begin()+r.dstOffset);
    CHECK((original==combined));
    // A long contiguous sequence and its fragmented counterpart.
    std::vector<VkBufferCopy> pages;
    for(uint64_t i=0;i<1024;i++) pages.push_back({(i+i/256)*4096,(i+i/256)*4096,4096});
    std::vector<VkBufferCopy> compressed;
    for(const auto& r:pages) append_capture_copy(compressed,r);
    CHECK((compressed.size()==4));
    compressed.clear();
    for(uint64_t i=0;i<pages.size();i++) append_capture_copy(compressed,{(i*2)*4096,(i*2)*4096,4096});
    CHECK((compressed.size()==pages.size()));
}
