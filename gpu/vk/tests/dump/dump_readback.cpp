// The frame dumps' readback (vk_dump.cpp) run for real against stubbed Vulkan calls: typed output (float, uint, sint,
// NaN/Inf, depth formats, RGB9E5), buffers, raw and statistics-only dumps, an open burst deferring, the wait for the
// completed submission and the cleanup; each with coherent or not and implicit host visibility or not (80 runs).
// A dump name at and past its 1024-byte buffer: one that fits is written whole, the name at the buffer's edge (1023
// bytes) included; a cut one (1024 bytes, a multi-byte character's second byte included) writes no file, raw file
// included, and is reported.
#define VK_NO_PROTOTYPES
#define _CRT_SECURE_NO_WARNINGS
#include "gpu/vk/perf_lines.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include "ls_paths.h"
#include "gpu/vk/compat/longshot_env.h"
#include <vulkan/vulkan.h>
#include "std_all.h"
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
namespace mkwvk {
struct Allocation {
    std::vector<uint8_t> gpu, cpu;
    bool copied=false, host=false, completed=false, destroyed=false;
};
using VmaAllocation=Allocation*;
struct Texture {
    VkImage image{}; VkSampleCountFlagBits samples=VK_SAMPLE_COUNT_1_BIT;
    VkImageAspectFlags aspect=VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageLayout layout=VK_IMAGE_LAYOUT_GENERAL;
    VkFormat format=VK_FORMAT_R32G32B32A32_SFLOAT;
    uint64_t gpu=0; int id=1;
    uint32_t levels=1,width=2,height=1,layers=1,depth=1;
    VkImageType type=VK_IMAGE_TYPE_2D;
};
inline bool is_depth_texture(const Texture* t) {
    return t && (t->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) != 0;
}
void texture_transition_layout(VkCommandBuffer, Texture* tex, VkImageLayout target, bool = false) {
    if (is_depth_texture(tex) && tex->image) tex->layout = target;
}
struct Device {VkPhysicalDevice physical{};} dev;
std::vector<std::unique_ptr<Allocation>> allocations;
std::vector<uint8_t> payload, png;
std::vector<std::string> lines;
bool coherent=false, implicit_host=false;
int invalidations=0;
int waits=0;
thread_local uint64_t work_epoch=0;   // (vk_work.h's counts, as vk_texture.cpp defines them: full_barrier reads and sets them)
thread_local bool other_work_since_barrier=true;
VkCommandBuffer last_barrier_cmd{};
uint64_t last_barrier_epoch=UINT64_MAX;
std::atomic<int64_t> st_barriers_left_out{0}, st_barriers_made{0};
struct GprofSpan { GprofSpan(VkCommandBuffer,const char*){} };
void logf(const char* format,...) {
    char b[2048];va_list a;va_start(a,format);vsnprintf(b,sizeof b,format,a);va_end(a);lines.emplace_back(b);
}
bool create_buffer(uint64_t n,VkBufferUsageFlags,bool,VkBuffer& b,VmaAllocation& a,void** map) {
    auto x=std::make_unique<Allocation>();x->gpu.resize(n);x->cpu.resize(n);
    a=x.get();b=reinterpret_cast<VkBuffer>(a);*map=x->cpu.data();allocations.push_back(std::move(x));return true;
}
void destroy_buffer(VkBuffer,VmaAllocation a){a->destroyed=true;}
bool create_image(const VkImageCreateInfo&,VkImage& i,VmaAllocation& a){i=reinterpret_cast<VkImage>(2);a=nullptr;return true;}
void destroy_image(VkImage,VmaAllocation){}
void invalidate_mapped(VmaAllocation a,uint64_t n) {
    if(!a->completed || n!=a->gpu.size()) {std::fprintf(stderr,"bad invalidate order/range\n");std::exit(9);}
    invalidations++;
    if(a->host) a->cpu=a->gpu;
}
void vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice,VkFormat,VkFormatProperties* p){p->optimalTilingFeatures=VK_FORMAT_FEATURE_BLIT_SRC_BIT;}
void vkCmdPipelineBarrier2(VkCommandBuffer,const VkDependencyInfo* d) {
    for(uint32_t i=0;i<d->memoryBarrierCount;i++) {
        const auto& b=d->pMemoryBarriers[i];
        bool transfer=(b.srcStageMask&(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT|VK_PIPELINE_STAGE_2_COPY_BIT))!=0;
        bool writes=(b.srcAccessMask&(VK_ACCESS_2_MEMORY_WRITE_BIT|VK_ACCESS_2_TRANSFER_WRITE_BIT))!=0;
        if(transfer && writes && (b.dstStageMask&VK_PIPELINE_STAGE_2_HOST_BIT) && (b.dstAccessMask&(VK_ACCESS_2_HOST_READ_BIT|VK_ACCESS_2_MEMORY_READ_BIT)))
            for(auto& a:allocations) if(a->copied&&!a->destroyed)a->host=true;
    }
    work_epoch++;
}
void copy_to(VkBuffer b,size_t n) {
    auto a=reinterpret_cast<Allocation*>(b);
    if(n!=a->gpu.size()||payload.size()!=n){std::fprintf(stderr,"bad copy range\n");std::exit(8);}
    a->gpu=payload;a->copied=true;a->host=implicit_host;work_epoch++;
}
void vkCmdCopyImageToBuffer(VkCommandBuffer,VkImage,VkImageLayout,VkBuffer b,uint32_t,const VkBufferImageCopy*){copy_to(b,payload.size());}
void vkCmdCopyBuffer(VkCommandBuffer,VkBuffer,VkBuffer b,uint32_t,const VkBufferCopy* c){copy_to(b,c->size);}
void vkCmdBlitImage(VkCommandBuffer,VkImage,VkImageLayout,VkImage,VkImageLayout,uint32_t,const VkImageBlit*,VkFilter){work_epoch++;}
void wait_value(uint64_t) {
    waits++;
    for(auto& a:allocations) if(a->copied&&!a->destroyed){a->completed=true;if(coherent&&a->host)a->cpu=a->gpu;}
}
std::string png_path;
void write_png(const char* path,const uint8_t* p,uint32_t w,uint32_t h){png_path=path;png.assign(p,p+(size_t)w*h*4);}
std::optional<std::string> env_path(const char* name){const char* v=std::getenv(name);return v?std::optional<std::string>(v):std::nullopt;}
int _mkdir(const char*){return 0;}
#ifdef _WIN32
int _wmkdir(const wchar_t*){return 0;}
#endif
#include "cut/dump_full_barrier.inc"
} // namespace mkwvk
bool raw_opened=false;   // (the raw file's open, recorded: a path cut by the buffer must never reach it)
FILE* raw_open(const char* path,const char* mode){raw_opened=true;return fopen(path,mode);}
#ifdef _WIN32
FILE* raw_wopen(const wchar_t* path,const wchar_t* mode){raw_opened=true;return _wfopen(path,mode);}
#define _wfopen raw_wopen
#else
#define fopen raw_open
#endif
#include "cut/dump_source.inc"
#ifdef _WIN32
#undef _wfopen
#else
#undef fopen
#endif
} // namespace mkwvk
namespace mkwvk {
void consume_dump(bool burst_open) {
    const uint64_t value=1;
    #include "cut/dump_caller.inc"
    ;
}
}
void require(bool ok,const char* what) {
    if(!ok){std::fprintf(stderr,"FAIL %s\n",what);std::exit(1);}
}
template<class T> void upload(const std::vector<T>& v) {
    mkwvk::payload.resize(v.size()*sizeof(T));
    std::memcpy(mkwvk::payload.data(),v.data(),mkwvk::payload.size());
}
static int run_one(const std::string& which,bool coh,bool imp) {
    using namespace mkwvk;
    dir=".";
    if(which.starts_with("long-path")) {   // (the formatted name, at and past the 1024-byte buffer)
        // The name snprintf makes: dir "/" %03d seq "_" what " #" id "_" %llx gpu ".png"; seq 0, id 1, gpu 0 here, so
        // the folder is as long as the wanted name less the rest: 1023 is the last that fits a 1024-byte buffer.
        const int fixed=1+3+1+(int)(which+" #1").size()+1+1+4;
        const int dirlen=which=="long-path-fit"?900:which=="long-path-over"?1100:which=="long-path-utf8"?1024:
                         (which=="long-path-at"?1023:1024)-fixed;
        dir=std::string(dirlen,'a');
        if(which=="long-path-utf8") dir[dir.size()-2]='\xc3',dir[dir.size()-1]='\xa9';   // (é, cut after its first byte)
    }
    coherent=coh;implicit_host=imp;
    Texture t;t.image=reinterpret_cast<VkImage>(1);
    const auto cmd=reinterpret_cast<VkCommandBuffer>(1);
    std::vector<uint8_t> expected{64,128,191,255,128,64,255,255};
    std::vector<float> floats{.25f,.5f,.75f,1.f,.5f,.25f,1.f,1.f};
    if(which=="empty") {
        consume_dump(false);require(waits==0 && invalidations==0 && png.empty(),"empty queue reads/waits");return 0;
    }
    dump_armed=true;
    if(which=="ssbo" || which=="ssbo-tail") {
        std::vector<uint32_t> words(which=="ssbo"?8:16384);
        words[1]=1;words[3]=2;words.back()=3;upload(words);
        dump_buffer(cmd,reinterpret_cast<VkBuffer>(5),12,which=="ssbo"?35:65539,"ssbo");
        expected.clear();
    } else {
        if(which=="uint") {
            t.format=VK_FORMAT_R32G32B32A32_UINT;
            upload(std::vector<uint32_t>{0,5,4000000000u,1,100,10,UINT32_MAX,1});
            expected={0,0,0,255,255,255,255,255};
        } else if(which=="sint") {
            t.format=VK_FORMAT_R32G32B32A32_SINT;
            upload(std::vector<int32_t>{INT32_MIN,-5,-2,1,INT32_MAX,5,2,1});
            expected={0,0,0,255,255,255,255,255};
        } else if(which=="nan-inf") {
            t.width=3;
            floats={.25f,.5f,.75f,1.f,std::numeric_limits<float>::quiet_NaN(),0,0,1,
                    std::numeric_limits<float>::infinity(),0,0,1};
            upload(floats);expected={64,128,191,255,255,0,255,255,0,255,0,255};
        } else if(which=="d16" || which=="d24" || which=="d32" || which=="depth-scaled") {
            t.aspect=VK_IMAGE_ASPECT_DEPTH_BIT;
            t.width=which=="depth-scaled"?64:4;
            t.format=which=="d16"?VK_FORMAT_D16_UNORM:which=="d24"?VK_FORMAT_D24_UNORM_S8_UINT:VK_FORMAT_D32_SFLOAT;
            if(which=="d16")upload(std::vector<uint16_t>{0,16384,32768,65535});
            else if(which=="d24")upload(std::vector<uint32_t>{0xaa000000,0xbb400000,0xcc800000,0xddffffff});
            else {
                floats.resize(t.width);
                for(uint32_t i=0;i<t.width;i++)floats[i]=(float)i/(t.width-1);
                upload(floats);
            }
            expected.clear();
            const uint32_t w=std::min(16u,t.width);
            for(uint32_t i=0;i<w;i++) {
                // Golden nearest sample positions, independent of the source expression.
                const float v=which=="depth-scaled"?(float)(i*4)/63.f:
                    (which=="d32"?(float)i/3.f:(i==0?0.f:i==1?.25f:i==2?.5f:1.f));
                const uint8_t x=(uint8_t)std::lround(v*255.f);
                expected.insert(expected.end(),{x,x,x,255});
            }
        } else if(which=="rgb9e5") {
            t.format=VK_FORMAT_B10G11R11_UFLOAT_PACK32;
            upload(std::vector<uint32_t>{(16u<<27)|(256u<<18)|(128u<<9)|64u,
                                        (16u<<27)|(64u<<18)|(256u<<9)|128u});
            expected={64,128,255,255,128,255,64,255};
        } else upload(floats);
        dump_image(cmd,&t,0,0,which.c_str());
    }
    require(dump_pending() && allocations.size()==1,"producer queues copy");
    consume_dump(true);
    require(waits==0 && invalidations==0 && png.empty() && !allocations[0]->destroyed,"open burst deferred");
    consume_dump(false);
    require(waits==1,"completed-submission wait");
    if(which=="ssbo" || which=="ssbo-tail") {
        const auto wanted=which=="ssbo"?"3 of 8 words not zero:":"3 of 16384 words not zero:";
        require(lines.size()==1 && lines[0].find(wanted)!=std::string::npos,"actual buffer nonzero statistics");
        require(lines[0].find(which=="ssbo"?"[7]=0x3":"[16383]=0x3")!=std::string::npos,"buffer tail visible");
    } else if(which=="stats") {
        require(png.empty() && lines.size()==1 && lines[0].find("mean 0.375 0.375 0.875 1")!=std::string::npos,"statistics-only values");
    } else if(which.starts_with("long-path")) {
        if(which=="long-path-fit" || which=="long-path-at") {
            require(!png.empty() && png_path.starts_with(dir+"/") && png_path.ends_with(".png"),"a path that fits is written whole");
            if(which=="long-path-at") require(png_path.size()==1023,"the name at the buffer's edge is 1023 bytes, whole");
        } else {
            require(png.empty(),"a path cut by the buffer writes no PNG");
            require(!lines.empty() && lines.back().find("path too long")!=std::string::npos,"the cut path is reported");
            if(which=="long-path-cut" || which=="long-path-raw")
                require(lines.back().find("path too long (1024 bytes")!=std::string::npos,"the name past the edge is exactly 1024 bytes");
            if(which=="long-path-raw") require(!raw_opened,"a raw file is not opened for a cut path");
        }
    } else {
        require(png==expected,"actual typed dump output");
        if(which=="nan-inf")require(lines[0].find("NaN 1, Inf 1 of 3")!=std::string::npos,"NaN/Inf statistics");
        if(which=="raw") {
            std::ifstream f;
            for(const auto& entry:std::filesystem::directory_iterator("."))
                if(entry.path().extension()==".f32")f=std::ifstream(entry.path(),std::ios::binary);
            std::vector<char> bytes((std::istreambuf_iterator<char>(f)),{});
            require(bytes.size()==8+floats.size()*sizeof(float),"raw size");
            uint32_t wh[2]{};memcpy(wh,bytes.data(),8);
            require(wh[0]==2 && wh[1]==1 && !memcmp(bytes.data()+8,floats.data(),floats.size()*4),"raw dimensions/pixels");
        }
    }
    require(!dump_pending() && allocations[0]->destroyed,"resource cleanup");
    consume_dump(false);require(waits==1,"consumed queue does not wait again");
    return 0;
}
static int run_case(const char* name) {
    // NAME is case:coherent:implicit, run in a fresh folder of its own
    std::string s = name;
    const size_t a = s.find(':'), b = s.rfind(':');
    TempDir run;
    std::filesystem::current_path(run.path);
    const int r = run_one(s.substr(0, a), s[a + 1] == '1', s[b + 1] == '1');
    std::filesystem::current_path(LS_BUILD);
    return r;
}

TEST_CASE("dump readback: typed output, cache and domain controls, wait and cleanup") {
    const char* cases[] = {"float", "uint", "sint", "nan-inf", "d16", "d24", "d32", "depth-scaled", "rgb9e5", "ssbo",
                           "ssbo-tail", "raw", "stats", "empty", "long-path-fit", "long-path-over", "long-path-utf8",
                           "long-path-at", "long-path-cut", "long-path-raw"};
    for (const char* c : cases)
        for (int coherent : {1, 0})
            for (int implicit : {1, 0}) {
                const std::string which = c;
                ScopedEnv d0("RX_VK_DUMP", nullptr), d1("RX_VK_DUMP_DIR", nullptr), d2("RX_VK_DUMP_PIXELS", nullptr);
                ScopedEnv w("RX_VK_DUMP_W", "16");
                ScopedEnv e9("RX_VK_DUMP_9E5", which == "rgb9e5" ? "1" : nullptr);
                ScopedEnv raw("RX_VK_DUMP_RAW", which == "raw" || which == "long-path-raw" ? "1" : nullptr);
                ScopedEnv nopng("RX_VK_DUMP_NOPNG", which == "stats" ? "1" : nullptr);
                const std::string name = which + ":" + std::to_string(coherent) + ":" + std::to_string(implicit);
                CAPTURE(name);
                const SelfRun r = run_self(name);
                CAPTURE(r.out);
                CHECK(r.status == 0);
            }
}
LS_SELF_MAIN(run_case)
