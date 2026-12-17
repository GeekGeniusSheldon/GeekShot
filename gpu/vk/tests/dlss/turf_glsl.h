// For the simulated turf's motion checks (#1449): the few GLSL names shaders/dlss_turf_shape.glsl uses, as C++, and that
// file itself, so the checks run the shader's own text (it keeps to the part of GLSL that is C++ too). All in a namespace:
// its abs and sqrt are not the C library's.
#pragma once
#include <cmath>

namespace turf_glsl {
typedef unsigned uint;
struct vec2 {
    float x = 0, y = 0;
    vec2() = default;
    vec2(float x_, float y_) : x(x_), y(y_) {}
};
struct vec3 {
    float x = 0, y = 0, z = 0;
    vec3() = default;
    vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
};
inline vec2 operator*(vec2 a, float k) { return {a.x * k, a.y * k}; }
inline vec3 operator+(vec3 a, vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline vec3 operator-(vec3 a, vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline vec3 operator-(vec3 a) { return {-a.x, -a.y, -a.z}; }
inline vec3 operator*(vec3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float inversesqrt(float v) { return 1.0f / std::sqrt(v); }
inline vec3 normalize(vec3 a) { return a * inversesqrt(dot(a, a)); }
inline float clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
inline float max(float a, float b) { return a > b ? a : b; }
inline float abs(float v) { return std::fabs(v); }
inline float sqrt(float v) { return std::sqrt(v); }
inline vec3 mix(vec3 a, vec3 b, float t) { return a * (1.0f - t) + b * t; }

#include "shaders/dlss_turf_shape.glsl"
} // namespace turf_glsl
