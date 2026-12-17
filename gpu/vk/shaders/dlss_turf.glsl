// (longshot, #1449) The simulated turf's motion (vk_temporal.cpp turf_motion): what its three stages share. The turf (the
// grass around Link) is drawn by the game's mesh programs from a pool of records, one a blade (48 bytes: gpu/vk/dlss_turf.h),
// which a compute program of the game's writes anew each frame, in an order that is not the frame before's. A blade's
// root (three words of its record) stays where it is; the direction it leans in (three more: the wind and what pushes
// it are in there) is what changes. So a blade is found again by its root: dlss_turf_keys.comp keeps each frame's
// directions in a table by the root, and dlss_turf.vert makes a blade's corners twice, with this frame's direction and
// with the frame before's.

// The push constants of all three stages (vk_temporal.cpp TurfPush)
layout(push_constant) uniform P {
    vec3 eye_now;       // (the camera's place as the game's turf stage has it, this frame)
    uint records_at;    // (the first record's byte in the records' binding)
    vec3 eye_then;      // (the frame before's)
    uint count_at;      // (the word of the header's binding that counts the pool's records)
    vec3 origin_now;    // (the turf block's origin: the blades' width and fade go by the distance from it)
    uint capacity;      // (the records the pool has room for)
    vec3 origin_then;
    uint type;          // (0: a blade of three corners; 1: a ribbon of six, four triangles)
    vec3 shape_now;     // (the turf block's width a unit of distance, and the fade's two terms)
    uint flat_now;      // (the turf block's flag that turns the fade off)
    vec3 shape_then;
    uint flat_then;
    float cut;          // (the game's alpha cut on the blade's outline; 0: none)
    uint tolerance;     // (the steps a blade may be off the scene's depth and still be drawn)
    float reach;        // (blades farther than this from the camera keep the motion under them; 0: every blade)
    uint mode;          // (bit 0: every pixel drawn gets one fixed motion, to see what is drawn; bit 1: the frame before's
                        // table is that frame's; bits 8-15: the pool's number in the frame; bits 16-20: the table's
                        // slots, as a power of two)
} pc;

// The table: slots of four words, a blade's tag (0: free) and its direction's three words; turf_slots() of them, a
// power of two that is twice the pools' room or more (gpu/vk/dlss_turf.h slots_for), kProbes tried for a blade
const uint kProbes = 16u;
uint turf_slots() { return 1u << ((pc.mode >> 16) & 31u); }
// The grid a root is rounded to for its key: finer than two blades are apart, coarser than a float's last bits
const float kGrid = 4096.0;

uint turf_mix(uint h) {
    h ^= h >> 16;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    h *= 0xc2b2ae35u;
    h ^= h >> 16;
    return h;
}

// A slot's first word: its blade's tag (kTagBits), or 0 when empty. kShared: a second blade had the same tag (two roots
// in one place of the grid, or two hashes alike); the slot's direction is the first one's alone, and no blade is paired
// with it in the next frame (dlss_turf_keys.comp, dlss_turf.vert)
const uint kTagBits = 0x7fffffffu, kShared = 0x80000000u;

// A root's first slot and its tag (never 0, its top bit clear), by its kind too (pc.type): the frame's pools share one
// table, and a blade and a ribbon on one root are two entries, not one shared slot
void turf_key(vec3 root, uint kind, out uint slot, out uint tag) {
    const ivec3 q = ivec3(floor(clamp(root * kGrid, vec3(-2.0e9), vec3(2.0e9))));
    const uint h = turf_mix(uint(q.x) ^ turf_mix(uint(q.y) ^ turf_mix(uint(q.z) ^ (0x9e3779b9u + kind))));
    slot = h & (turf_slots() - 1u);
    tag = (turf_mix(h ^ 0x7f4a7c15u) & kTagBits) | 1u;
}
