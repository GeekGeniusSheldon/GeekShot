// DLSS 5's composite blend (shaders/dlss_nr_composite.comp, its OkLab and composition cut) run on the CPU on chosen
// pixels: the detail and colour strengths and the highlight guard, as the Bloodborne port composes them.
#include "check.h"
#include "std_all.h"
namespace glsl {   // (GLSL's types and functions, as much as the cut needs)
struct vec3 {
    double x,y,z;
    vec3():x(0),y(0),z(0){} explicit vec3(double v):x(v),y(v),z(v){} vec3(double a,double b,double c):x(a),y(b),z(c){}
    double& operator[](int i) { return i==0 ? x : i==1 ? y : z; }
    vec3& operator*=(double s) { x*=s;y*=s;z*=s;return *this; }
};
vec3 operator+(vec3 a,vec3 b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
vec3 operator-(vec3 a,vec3 b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
vec3 operator*(vec3 a,vec3 b) { return {a.x*b.x,a.y*b.y,a.z*b.z}; }
vec3 operator*(vec3 a,double s) { return {a.x*s,a.y*s,a.z*s}; }
vec3 operator*(double s,vec3 a) { return a*s; }
double dot(vec3 a,vec3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
vec3 mix(vec3 a,vec3 b,double t) { return a+(b-a)*t; }
double clamp(double v,double lo,double hi) { return std::min(std::max(v,lo),hi); }
double max(double a,double b) { return std::max(a,b); }
double min(double a,double b) { return std::min(a,b); }
vec3 max(vec3 a,vec3 b) { return {std::max(a.x,b.x),std::max(a.y,b.y),std::max(a.z,b.z)}; }
double pow(double a,double b) { return std::pow(a,b); }
vec3 pow(vec3 a,vec3 b) { return {std::pow(a.x,b.x),std::pow(a.y,b.y),std::pow(a.z,b.z)}; }
vec3 abs(vec3 a) { return {std::fabs(a.x),std::fabs(a.y),std::fabs(a.z)}; }
vec3 sign(vec3 a) { auto s=[](double v){ return double((v>0)-(v<0)); }; return {s(a.x),s(a.y),s(a.z)}; }
struct mat3 {   // (GLSL's: column-major)
    double m[9];
    mat3(double a,double b,double c,double d,double e,double f,double g,double h,double i):m{a,b,c,d,e,f,g,h,i}{}
};
vec3 operator*(const mat3& M,vec3 v) {
    return {M.m[0]*v.x+M.m[3]*v.y+M.m[6]*v.z,M.m[1]*v.x+M.m[4]*v.y+M.m[7]*v.z,M.m[2]*v.x+M.m[5]*v.y+M.m[8]*v.z};
}
const vec3 Y = vec3(0.2126, 0.7152, 0.0722);
struct { double detail=1,color=1,guard=8; } pc;
#include "cut/nr_composite_oklab.inc"
vec3 compose(vec3 al,vec3 bl) {
    vec3 c;
    {
#include "cut/nr_composite_compose.inc"
    return c;
}
bool near(vec3 a,vec3 b,double e) { return std::fabs(a.x-b.x)<e && std::fabs(a.y-b.y)<e && std::fabs(a.z-b.z)<e; }
double light(vec3 c) { return dot(c,Y); }
} // namespace glsl
using namespace glsl;
TEST_CASE("DLSS 5's composite blend: detail, colour and the highlight guard") {
    const vec3 skin(0.40,0.22,0.15), grey(0.2,0.2,0.2), dark(0.001,0.001,0.001);
    // (OkLab there and back)
    CHECK((near(from_oklab(to_oklab(skin)),skin,1e-7)));
    // detail 0: the upscaler's picture, whatever the model says, and whatever the colour strength (above 1 too:
    // none of the model's picture, so none of its extra chroma)
    pc.detail=0;pc.guard=2;
    for (double colour : {0.0,1.0,1.26,2.0}) {
        pc.color=colour;
        CHECK((near(compose(skin,vec3(0.9,0.1,0.1)),skin,1e-9)));
    }
    // detail 1, colour 1, a guard it never reaches: the model's picture
    pc.detail=1;pc.color=1;pc.guard=8;
    const vec3 model(0.45,0.25,0.16);
    CHECK((near(compose(skin,model),model,1e-9)));
    // colour 0: the picture's own hue at the model's light
    pc.color=0;
    vec3 c=compose(skin,model);
    CHECK((std::fabs(c.x/c.y-skin.x/skin.y)<1e-9 && std::fabs(c.z/c.y-skin.z/skin.y)<1e-9));
    CHECK((std::fabs(light(c)-light(model))<1e-3));
    // the guard: a model four times brighter is held to twice the light, and four times darker to half
    pc.color=1;pc.guard=2;
    CHECK((std::fabs(light(compose(grey,grey*4.0))/light(grey)-2.0)<2e-2));   // (within the ratio's small floor)
    CHECK((std::fabs(light(compose(grey,grey*0.25))/light(grey)-0.5)<2e-2));
    // detail above 1 raises the change in light to a power: 1.5 brighter at detail 2 is 2.25 brighter (guard 8)
    pc.detail=2;pc.guard=8;
    CHECK((std::fabs(light(compose(grey,grey*1.5))/light(grey)-2.25)<1e-2));
    // ... and leaves an unchanged pixel alone
    CHECK((near(compose(skin,skin),skin,1e-9)));
    // a dark pixel's ratio eases to one (the floor): a small edit there passes whole, not clamped to the guard and back
    // each frame, where the same ratio on a lit pixel is held to it
    pc.detail=1;pc.guard=2;
    CHECK((std::fabs(light(compose(dark,dark*3.0))-light(dark*3.0))<1e-9));
    CHECK((light(compose(grey,grey*3.0))<light(grey)*2.05));
    // an empty answer: the picture as it was
    CHECK((near(compose(skin,vec3(0)),skin,1e-9)));
    // colour above 1: more chroma at the same light, within 0..1
    pc.color=1.5;pc.guard=8;
    vec3 vivid=compose(skin,model);
    CHECK((std::fabs(light(vivid)-light(model))<2e-2));
    CHECK((vivid.x>=0 && vivid.y>=0 && vivid.z>=0 && vivid.x<=1 && vivid.y<=1 && vivid.z<=1));
    CHECK(((vivid.x-vivid.z)>(model.x-model.z)));
    // ... in step with the detail strength up to 1: at detail 0.5, half the extra chroma of the halfway picture (1.25
    // for 1.5); from detail 1, all of it (detail 2, an unchanged pixel: the colour strength's chroma alone, as the
    // Bloodborne port)
    pc.detail=0.5;
    const vec3 halfway=mix(skin,model,0.5);
    vec3 half_boost=compose(skin,model), lab=to_oklab(halfway);
    const vec3 want=from_oklab(vec3(lab.x,lab.y*1.25,lab.z*1.25));
    CHECK((near(half_boost,want,1e-6)));
    pc.detail=2;
    lab=to_oklab(skin);
    CHECK((near(compose(skin,skin),from_oklab(vec3(lab.x,lab.y*1.5,lab.z*1.5)),1e-6)));
}
