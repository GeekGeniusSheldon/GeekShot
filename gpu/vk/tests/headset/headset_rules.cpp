// The headset's rules (headset_rules.h): where the screen stands for any head, which copy of the picture is written and which
// shown, what each session state asks for, the runtime's lists; each rule broken on purpose (mutants). And from the
// sources: OpenXR never linked, the session states openxr.h's, queue-using calls under its lock, the row off one test.
#include "check.h"
#include <cctype>
#include <cmath>
#include "cut/headset_rules.inc"
using namespace mkwvk::headset_rules;
#define RULE(what, ...) CHECK_MESSAGE((__VA_ARGS__), what)
static bool near(float a, float b) { return std::fabs(a - b) < 1e-3f; }
static Quat about(float x, float y, float z, float degrees) {
    const float h = degrees / 57.29578f / 2;
    return {x * std::sin(h), y * std::sin(h), z * std::sin(h), std::cos(h)};
}
static Quat mul(const Quat& a, const Quat& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

TEST_CASE("the headset's rules") {
    // the screen: for every turn of the head it is upright, at its height, kScreenMetres away, facing it, where the head looks
    const Vec3 at{1, 1.6f, -2};
    for (int yaw = -180; yaw <= 180; yaw += 15)
        for (int pitch = -85; pitch <= 85; pitch += 17)
            for (int roll = -60; roll <= 60; roll += 30) {
                const Quat turn = mul(mul(about(0, 1, 0, (float)yaw), about(1, 0, 0, (float)pitch)), about(0, 0, 1, (float)roll));
                const Pose p = screen_place({turn, at});
                const Vec3 up = rotate(p.turn, {0, 1, 0}), face = rotate(p.turn, {0, 0, 1});
                const float a = (float)yaw / 57.29578f;
                RULE("upright", near(up.x, 0) && near(up.y, 1) && near(up.z, 0));
                RULE("at the head's height", near(p.place.y, at.y));
                RULE("where the head looks", near(p.place.x, at.x - std::sin(a) * kScreenMetres) &&
                                                  near(p.place.z, at.z - std::cos(a) * kScreenMetres));
                RULE("facing the head", near(face.x, std::sin(a)) && near(face.z, std::cos(a)));
            }
    for (const float pitch : {90.0f, -90.0f}) {   // (straight up, straight down: the way the rest of the head points)
        const Pose p = screen_place({mul(about(0, 1, 0, 40), about(1, 0, 0, pitch)), {}});
        const float a = 40 / 57.29578f;
        RULE("straight up or down", near(p.place.x, -std::sin(a) * kScreenMetres) && near(p.place.z, -std::cos(a) * kScreenMetres) &&
                                         near(p.place.y, 0));
    }
    const Size wide = screen_size(1920, 1080), odd = screen_size(2389, 1000);
    RULE("the picture's shape", near(wide.w / wide.h, 16.0f / 9) && near(odd.w / odd.h, 2.389f) && near(wide.w, odd.w));
    RULE("70 degrees", near(2 * std::atan(wide.w / 2 / kScreenMetres) * 57.29578f, 70));
    // an eye of its own turn, either way round, and a straight one
    RULE("canted", eye_turned(about(0, 1, 0, 5)) && eye_turned(about(0, -1, 0, 5)) && eye_turned(about(0, 0, 1, 3)));
    RULE("straight", !eye_turned({}) && !eye_turned({0, 0, 0, -1}) && !eye_turned(about(0, 1, 0, 0.2f)));
    // the slots
    {
        const uint64_t none[4] = {0, 0, 0, 0}, some[4] = {7, 9, 8, 12}, all[4] = {10, 11, 12, 13};
        RULE("nothing yet", newest_slot(none, 4, 50) == -1 && free_slot(none, 4, 0, -1) == 0);
        RULE("the newest done", newest_slot(some, 4, 11) == 1 && newest_slot(some, 4, 12) == 3 && newest_slot(some, 4, 6) == -1);
        RULE("the lowest free", free_slot(some, 4, 11, -1) == 0);
        RULE("not the one read", free_slot(some, 4, 11, 0) == 2);
        RULE("not one still pending", free_slot(all, 4, 10, -1) == -1 && free_slot(all, 4, 11, -1) == 0);
        RULE("not the newest", free_slot(all, 4, 10, 2) == -1 && free_slot(all, 4, 11, 0) == -1);
    }
    {   // (a run: the game ahead of the GPU by up to 3 pictures, the reader slow: one being read is never written, and
        // the newest done is never lost)
        uint64_t values[6] = {}, done = 0, value = 0;
        int reading = -1, left_out = 0;
        uint64_t read_value = 0;
        for (int step = 0; step < 5000; step++) {
            if (step % 7 < 4 && value < done + 3) {
                const int before = newest_slot(values, 6, done);
                const int k = free_slot(values, 6, done, reading);
                value++;
                if (k < 0) left_out++;
                else {
                    RULE("a picture being read is never written", k != reading);
                    RULE("the newest is kept", k != before);
                    values[k] = value;
                }
            }
            if (step % 3 == 0 && done < value) done++;
            if (step % 11 == 0) reading = newest_slot(values, 6, done), read_value = reading >= 0 ? values[reading] : 0;
            RULE("the picture read is the same until given back", reading < 0 || values[reading] == read_value);
            if (step % 11 == 8) reading = -1;
        }
        RULE("six are enough for three ahead", left_out == 0);
    }
    // the session: every state there is
    for (int state = 0; state <= 8; state++) {
        const Act want = state == 2 ? Act::Begin : state == 6 ? Act::End : state >= 7 ? Act::Quit : Act::None;
        RULE("session state", session_act(state) == want);
        RULE("placed again", session_places(state) == (state == 3));
    }
    // the lists
    RULE("a format", pick<int64_t>({43, 50, 37}, {37, 44, 50}, 0) == 50 && pick<int64_t>({43}, {44}, 0) == 0 &&
                          pick<int64_t>({43}, {}, 0) == 0);
    const auto w = words(std::string("VK_KHR_a VK_KHR_b  VK_KHR_c\0", 28));
    RULE("extension names", w.size() == 3 && w[0] == "VK_KHR_a" && w[1] == "VK_KHR_b" && w[2] == "VK_KHR_c");
    RULE("no names", words("").empty() && words(std::string("\0", 1)).empty() && words(" ").empty());
    // the session's queue: the replay family's next after the replay's and the present gate's, none where the family is full
    RULE("NVIDIA's 16 queues, the gate's taken: the third", session_queue(16, 2) == 2);
    RULE("no gate: the second", session_queue(16, 1) == 1);
    RULE("two queues, the gate's taken: the replay's", session_queue(2, 2) == -1);
    RULE("one queue: the replay's", session_queue(1, 1) == -1);
    RULE("three queues, the gate's taken: the third", session_queue(3, 2) == 2);
}
