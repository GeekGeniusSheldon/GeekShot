// The screenshots' PNG writer (vk_replay.cpp crc32, write_png_file, write_png and the shot's announcing thread, cut) on a
// stand-in file system: a capture is published whole or the previous one kept, handles closed, failures said a bounded number
// of times, collisions and parallel writers handled; each PNG is decoded here (chunks, CRCs, stored deflate, Adler-32).
#include "self_run.h"
#include "std_all.h"
#include <array>
#include <cerrno>
#include <condition_variable>
#include <exception>
#include <filesystem>
static void need(bool ok,const char* why){if(!ok){std::fprintf(stdout,"FAIL: %s\n",why);std::fflush(stdout);std::_Exit(1);}}
std::mutex mu;
std::map<std::string,std::vector<uint8_t>> files;
struct Stream{std::string path;};
std::map<FILE*,std::unique_ptr<Stream>> live;
std::vector<std::string> messages;
std::string mode;
unsigned writes=0,closes=0,fail_write=0;
const std::vector<uint8_t> previous={'p','r','e','v','i','o','u','s'};
void logf(const char* format,...){char text[2048];va_list args;va_start(args,format);std::vsnprintf(text,sizeof text,format,args);va_end(args);std::lock_guard lk(mu);messages.emplace_back(text);}
FILE* png_open(const char* name,const char* access){
    std::lock_guard lk(mu);
    if(mode=="open-failure"){errno=EACCES;return nullptr;}
    if(std::strchr(access,'x') && files.count(name)){errno=EEXIST;return nullptr;}
    files[name].clear();auto s=std::make_unique<Stream>();s->path=name;
    FILE* f=reinterpret_cast<FILE*>(s.get());live.emplace(f,std::move(s));return f;
}
size_t png_write(const void* data,size_t size,size_t count,FILE* f){
    std::lock_guard lk(mu);auto& out=files.at(live.at(f)->path);writes++;
    const bool fail=(fail_write && writes==fail_write);
    size_t n=size*count;if(fail && n)n--;
    auto p=static_cast<const uint8_t*>(data);out.insert(out.end(),p,p+n);
    if(fail){errno=ENOSPC;return size?n/size:0;}return count;
}
int png_close(FILE* f){std::lock_guard lk(mu);need(live.erase(f)==1,"exactly one close per owned stream");closes++;if(mode=="close-failure"){errno=ENOSPC;return EOF;}return 0;}
int png_remove(const char* path){std::lock_guard lk(mu);if(mode=="cleanup-failure"){errno=EACCES;return -1;}if(!files.erase(path)){errno=ENOENT;return -1;}return 0;}
int png_rename(const char* from,const char* to){
    std::lock_guard lk(mu);if(mode=="publish-failure"){errno=EACCES;return -1;}
    files[to]=std::move(files.at(from));files.erase(from);return 0;
}
[[maybe_unused]] unsigned png_last_error(){return 5;}
#ifndef MOVEFILE_REPLACE_EXISTING
#define MOVEFILE_REPLACE_EXISTING 1
#endif
#ifdef _WIN32
// (the writer takes UTF-8 as wide paths on Windows: the stand-ins spell them back as the fake file system's names)
static std::string narrow(const wchar_t* text){const auto bytes=std::filesystem::path(text).u8string();return std::string(bytes.begin(),bytes.end());}
static FILE* png_wopen(const wchar_t* name,const wchar_t* access){return png_open(narrow(name).c_str(),narrow(access).c_str());}
static int png_wremove(const wchar_t* name){return png_remove(narrow(name).c_str());}
static int png_wmove(const wchar_t* from,const wchar_t* to,unsigned){return png_rename(narrow(from).c_str(),narrow(to).c_str())==0;}
#define _wfopen png_wopen
#define _wremove png_wremove
#define MoveFileExW png_wmove
#endif
#define fopen png_open
#define fwrite png_write
#define fclose png_close
#define remove png_remove
#define rename png_rename
#define GetLastError png_last_error
#include "cut/png_writer.inc"
#undef fopen
#undef fwrite
#undef fclose
#undef remove
#undef rename
#undef GetLastError
#ifdef _WIN32
#undef _wfopen
#undef _wremove
#undef MoveFileExW
#endif
const uint32_t kShotW=257,kShotH=251;
void announce(std::shared_ptr<std::vector<uint8_t>> px, std::string path, long long at_present) {
#include "cut/png_announce.inc"
}
static std::vector<uint8_t> pixels(unsigned seed){
    std::vector<uint8_t> out(size_t(kShotW)*kShotH*4);
    for(size_t i=0;i<out.size();i+=4){out[i]=uint8_t(seed);out[i+1]=73;out[i+2]=211;out[i+3]=127;}
    return out;
}
static bool saved(const std::string& path,unsigned seed){auto rgba=pixels(seed);return write_png(path.c_str(),rgba.data(),kShotW,kShotH);}
static uint32_t be32(const uint8_t* p){return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];}
static uint32_t crc_of(const uint8_t* p,size_t n){   // (written here, not the writer's crc32)
    uint32_t c=0xFFFFFFFFu;
    for(size_t i=0;i<n;i++){c^=p[i];for(int k=0;k<8;k++)c=(c>>1)^(0xEDB88320u&(0u-(c&1)));}
    return ~c;
}
static void decode(const std::vector<uint8_t>& d){   // (a complete PNG of the 257x251 shot: its chunks, then the zlib stream)
    need(d.size()>8 && !std::memcmp(d.data(),"\x89PNG\r\n\x1a\n",8),"PNG signature");
    size_t at=8;std::vector<uint8_t> z;std::string kinds;
    while(at<d.size()){
        need(at+12<=d.size(),"whole chunk head");
        const uint32_t n=be32(&d[at]);need(n<=0x7fffffff && at+12+n<=d.size(),"chunk length");
        const std::string kind(reinterpret_cast<const char*>(&d[at+4]),4);kinds+=kind;
        need(crc_of(&d[at+4],n+4)==be32(&d[at+8+n]),"chunk CRC");
        if(kind=="IHDR")need(n==13 && be32(&d[at+8])==257 && be32(&d[at+12])==251 && !std::memcmp(&d[at+16],"\x08\x02\0\0\0",5),"IHDR");
        if(kind=="IDAT")z.insert(z.end(),d.begin()+at+8,d.begin()+at+8+n);
        at+=n+12;
    }
    need(at==d.size() && kinds=="IHDRIDATIEND","chunks");
    need(z.size()>=6 && (z[0]*256+z[1])%31==0 && (z[0]&15)==8,"zlib header");
    std::vector<uint8_t> raw;size_t p=2;int blocks=0;
    for(bool last=false;!last;blocks++){   // (stored blocks: the writer's own)
        need(p+5<=z.size() && (z[p]&6)==0,"a stored deflate block");last=z[p]&1;
        const unsigned len=z[p+1]|z[p+2]<<8,nlen=z[p+3]|z[p+4]<<8;need((len^0xFFFF)==nlen && p+5+len<=z.size(),"block length");
        raw.insert(raw.end(),z.begin()+p+5,z.begin()+p+5+len);p+=5+len;
    }
    uint32_t a=1,b2=0;for(uint8_t c:raw){a=(a+c)%65521;b2=(b2+a)%65521;}
    need(p+4==z.size() && be32(&z[p])==(b2<<16|a),"Adler-32");
    need(blocks>1 && raw.size()==(257*3+1)*251,"more than one 65535-byte block");   // (filter byte, then RGB)
    const uint8_t seed=raw[1];need(seed>=1 && seed<=19,"seed");
    for(size_t r=0;r<251;r++){need(raw[r*(257*3+1)]==0,"filter none");for(size_t x=0;x<257;x++)need(raw[r*(257*3+1)+1+x*3]==seed && raw[r*(257*3+1)+2+x*3]==73 && raw[r*(257*3+1)+3+x*3]==211,"pixel");}
}
static void emit(const char*){for(auto& [name,data]:files)if(name.ends_with(".png") && data!=previous)decode(data);}
static int run_case(const std::string& name){
    mode=name;const std::string target="capture.png";files[target]=previous;
    if(mode.starts_with("write-"))fail_write=unsigned(std::atoi(mode.c_str()+6));
    if(mode=="cleanup-failure" || mode=="announce-failure")fail_write=1;
    if(mode=="bounded-report"){
        mode="open-failure";for(int i=0;i<30;i++)need(!saved(target,17),"every failed capture returns false");
        need(!messages.empty() && messages.size()<=8,"failure diagnostics remain bounded");
        need(files[target]==previous && live.empty(),"repeated failure preserves prior capture and handles");
        mode="healthy";need(saved(target,19),"capture still recovers after report limit");emit(nullptr);return 0;
    }
    if(mode=="invalid"){
        uint8_t one[4]{};
        need(!write_png(target.c_str(),one,0,1),"zero width rejected");
        need(!write_png(target.c_str(),one,UINT32_MAX,1),"PNG width limit rejected");
        need(!write_png(target.c_str(),one,1000000,1000000),"oversized IDAT rejected before source access");
        need(!write_png(nullptr,one,1,1) && !write_png("",one,1,1) && !write_png(target.c_str(),nullptr,1,1),"missing input/path rejected");
        need(files.size()==1 && files[target]==previous && !writes && !closes,"invalid input leaves destination untouched");return 0;
    }
    if(mode=="parallel" || mode=="same-target"){
        std::atomic<unsigned> ready{0};std::atomic<bool> go{false};std::vector<std::thread> workers;
        for(unsigned i=1;i<=12;i++)workers.emplace_back([&,i]{ready++;while(!go.load())std::this_thread::yield();need(saved(mode=="same-target"?target:std::to_string(i)+".png",i),"concurrent capture succeeds");});
        while(ready.load()!=12)std::this_thread::yield();
        go=true;
        for(auto& t:workers)t.join();
        need(live.empty(),"parallel files all closed");emit(nullptr);return 0;
    }
    if(mode=="collisions" || mode=="collision-limit"){
        unsigned count=mode=="collisions"?3:128;
        for(unsigned i=0;i<count;i++)files[target+".part."+std::to_string(i)]=previous;
        bool ok=saved(target,17);need(ok==(mode=="collisions"),"bounded exclusive creation");
        for(unsigned i=0;i<count;i++)need(files[target+".part."+std::to_string(i)]==previous,"foreign collision preserved");
        if(!ok){need(files[target]==previous,"collision failure preserves target");mode="healthy";need(saved(target,19),"next capture retries after collisions");}
        emit(nullptr);return 0;
    }
    if(mode=="announce-failure" || mode=="announce-success"){
        auto px=std::make_shared<std::vector<uint8_t>>(pixels(17));announce(px,target,1);
        bool success=mode=="announce-success";
        unsigned said=0;for(auto& m:messages)said+=m.find("written to")!=std::string::npos;
        need(said==(success?1u:0u),"success announcement matches actual publication");
        need(success || files[target]==previous,"failed announced capture preserves target");emit(nullptr);return 0;
    }
    const bool healthy=mode=="healthy";
    bool ok=saved(target,17);need(ok==healthy,"publication status reflects write/close/replace result");
    need(live.empty(),"all file handles closed on success and failure");
    if(!healthy){
        need(files[target]==previous,"failed capture preserves previous complete file");
        need(!messages.empty() && messages.back().find("capture.png")!=std::string::npos,"failure identifies capture path");
        need(files.size()==(mode=="cleanup-failure"?2u:1u),"only owned incomplete temporary may remain on cleanup failure");
        if(mode=="cleanup-failure")return 0;
        mode="healthy";fail_write=0;need(saved(target,19),"subsequent capture recovers without disabling output");
    }
    emit(nullptr);return 0;
}

TEST_CASE("PNG publication") {
    std::vector<std::string> cases{"healthy", "invalid", "bounded-report", "open-failure", "close-failure", "publish-failure", "cleanup-failure",
                                   "collisions", "collision-limit", "parallel", "same-target", "announce-success", "announce-failure"};
    for (int i = 1; i <= 12; i++) cases.push_back("write-" + std::to_string(i));
    for (const std::string& c : cases) {
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, c, ": ", r.out);
    }
}
LS_SELF_MAIN(run_case)
