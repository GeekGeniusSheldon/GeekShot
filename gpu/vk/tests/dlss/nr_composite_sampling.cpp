// DLSS 5's composite sampling and debug branch (shaders/dlss_nr_composite.comp, cut) on the CPU with bounds-checked
// textures, the output larger than the render and model inputs.
#include "check.h"
#include "std_all.h"
struct vec2;
struct ivec2 {
    int x,y;
    explicit ivec2(int v):x(v),y(v){} ivec2(int a,int b):x(a),y(b){}
    explicit ivec2(vec2 v);
};
struct vec2 {
    float x,y;
    vec2(float a,float b):x(a),y(b){} explicit vec2(ivec2 v):x(float(v.x)),y(float(v.y)){}
};
ivec2::ivec2(vec2 v):x(int(v.x)),y(int(v.y)){}
vec2 operator*(vec2 a,vec2 b) { return {a.x*b.x,a.y*b.y}; }
vec2 operator-(vec2 a,float b) { return {a.x-b,a.y-b}; }
ivec2 operator+(ivec2 a,ivec2 b) { return {a.x+b.x,a.y+b.y}; }
ivec2 operator-(ivec2 a,int b) { return {a.x-b,a.y-b}; }
vec2 floor(vec2 v) { return {std::floor(v.x),std::floor(v.y)}; }
vec2 fract(vec2 v) { return {v.x-std::floor(v.x),v.y-std::floor(v.y)}; }
ivec2 clamp(ivec2 v,ivec2 lo,ivec2 hi) { return {std::clamp(v.x,lo.x,hi.x),std::clamp(v.y,lo.y,hi.y)}; }
struct vec4 { float x,y,z,w; };
vec4 mix(vec4 a,vec4 b,float t) { return {a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.z+(b.z-a.z)*t,a.w+(b.w-a.w)*t}; }
struct sampler2D { int width,height; } hdr_original{40,20};
ivec2 textureSize(sampler2D t,int) { return {t.width,t.height}; }
vec4 texelFetch(sampler2D t,ivec2 p,int) {
    CHECK((p.x>=0 && p.y>=0 && p.x<t.width && p.y<t.height));
    return {float(p.x),float(p.y),1,1};
}
struct { int debug_view=1,hdr=2; ivec2 input_size{10,5},original_size{20,10}; } pc;
ivec2 dst{29,14};vec2 uv{29.5f/30,14.5f/15};
vec4 a{-1,-2,-3,1},stored{};
int result=0;
void imageStore(int,ivec2,vec4 value) { stored=value; }
#include "cut/nr_composite_sample_low.inc"
void debug_pixel() {
#include "cut/nr_composite_debug.inc"
    CHECK((false));
}
TEST_CASE("DLSS 5's composite samples the original within bounds at every size") {
    for(int hdr : {1,2}) {
        pc.hdr=hdr;
        for(int y=0;y<15;++y) for(int x=0;x<30;++x) {
            dst={x,y};uv={(x+.5f)/30,(y+.5f)/15};
            debug_pixel();
            CHECK((std::abs(stored.x-std::clamp(uv.x*20-.5f,0.f,19.f))<.0001f));
            CHECK((std::abs(stored.y-std::clamp(uv.y*10-.5f,0.f,9.f))<.0001f));
        }
    }
    pc.hdr=0;debug_pixel();CHECK((stored.x==a.x && stored.y==a.y));
}
