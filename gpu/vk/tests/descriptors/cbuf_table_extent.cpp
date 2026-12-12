// A uniform binding's range (vk_draw.cpp uniform_range, cut) includes the reads of the global-buffer table the translator
// generates (with the simulated-turf storage encoding, shader_info.h): a bank's range, non-global programs, the minimum.
#include "check.h"
#include "std_all.h"
#include <array>
struct Descriptor { uint32_t cbuf_index,cbuf_offset,count; };
struct Info { static constexpr uint32_t MAX_CBUFS=18;bool uses_global_memory=false;
    std::array<uint32_t,MAX_CBUFS> constant_buffer_used_sizes{};std::vector<Descriptor> storage_buffers_descriptors; };
namespace Shader { using Info=::Info; using u32=uint32_t; using StorageBufferDescriptor=::Descriptor;
#include "cut/sim_turf_storage.inc"
}
struct Stage { Info info; };
uint32_t extent(const Stage& st,uint32_t index) {
#include "cut/uniform_used.inc"
#include "cut/uniform_rounded.inc"
    return n;
}
TEST_CASE("a uniform binding's range covers the generated global-buffer table's reads") {
    unsigned cases=0;
    for(uint32_t size : {0x690u,0x6a0u,0x780u,0x790u}) {
        Stage st;st.info.uses_global_memory=true;st.info.constant_buffer_used_sizes[0]=size;
        st.info.storage_buffers_descriptors={{0,0x880,3}};
        CHECK_MESSAGE(extent(st,0)==0x8b0, "the generated table needs 0x8b0");
        ++cases;
        st.info.uses_global_memory=false;
        CHECK(extent(st,0)==size);
        ++cases;
    }
    Stage st;st.info.uses_global_memory=true;st.info.constant_buffer_used_sizes[4]=0x100;
    st.info.storage_buffers_descriptors={{0,0x880,3},{4,0xe0,16},{2,0x20,1}};
    CHECK(extent(st,4)==0x1e0);CHECK(extent(st,2)==0x30);
    cases+=2;
    st.info.constant_buffer_used_sizes[0]=0xa00;
    CHECK(extent(st,0)==0xa00);
    st.info.storage_buffers_descriptors.clear();st.info.constant_buffer_used_sizes[0]=0;
    CHECK(extent(st,0)==16);CHECK(extent(st,99)==16);
    cases+=3;
    CHECK(cases==13u);
}
