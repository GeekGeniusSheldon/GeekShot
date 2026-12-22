// coat_spirv.h on a fragment module made here, of the shape of the game's lit programs (nothing of the game's): the patched module is
// valid SPIR-V, its base colour, roughness, normal and ambient are the coat's from the place on, and nothing before it; a module
// without one of them is left as it was, with why.
#include "std_all.h"

#include "coat_spirv.h"
#include "rt_gi_spirv.h"
#include "source_text.h"

namespace {

const char* const kLayout = "--uniform-buffer-standard-layout";   // (its constants are a plain array of floats, as the game's)

enum : uint32_t { FMA = 50, INVERSESQRT = 32 };

struct Options {
    bool colour_known = true;   // (the base colour's three channels made before the loop; else one constant)
    bool hemisphere = true;     // (the ambient that names the normal's y)
    bool turned = true;         // (N . L is there twice, so the normal's x and z are told)
    bool frag_coord = false;    // (the module has gl_FragCoord already)
    bool phi = false;           // (the colour goes into the loop as a phi of itself, as most do)
    int early = 0;              // (how many products and sums are made of the first channel's ambient before the last channel's is)
    bool apart = false;         // (the last channel's ambient is made in a block of its own, as a terrain's)
    uint32_t order[3] = {0, 1, 2};   // (the channel each of the three stands for)
    bool sun_tells = true;      // (each reads its own word of the sun's colour)
    bool sampled = false;       // (the colour is a texture's; else an input's, whose channels say nothing)
    bool ambient_tells = true;  // (each is multiplied with its ambient, as it is)
};

/// A lit program, written out: inputs a colour and a normal; c6 the light block; three diffuse and three specular accumulators
struct Lit {
    std::vector<uint32_t> head, names, marks, types, code;
    uint32_t next = 1;
    uint32_t colour[3], normal[3], a2, ambient[3];
    uint32_t lit_by[3];   // (the products whose first factor is the colour the lights take)
    std::vector<uint32_t> early;

    static void put(std::vector<uint32_t>& to, uint32_t op, std::initializer_list<uint32_t> w) {
        to.push_back(static_cast<uint32_t>(w.size() + 1) << 16 | op), to.insert(to.end(), w);
    }
    uint32_t type(uint32_t op, std::initializer_list<uint32_t> w) {
        const uint32_t id = next++;
        types.push_back(static_cast<uint32_t>(w.size() + 2) << 16 | op), types.push_back(id), types.insert(types.end(), w);
        return id;
    }
    uint32_t typed(std::vector<uint32_t>& to, uint32_t op, uint32_t of, std::initializer_list<uint32_t> w) {
        const uint32_t id = next++;
        to.push_back(static_cast<uint32_t>(w.size() + 3) << 16 | op), to.push_back(of), to.push_back(id), to.insert(to.end(), w);
        return id;
    }
    std::vector<uint32_t> made(const Options& k) {
        const uint32_t glsl = next++, main = next++;
        const uint32_t nothing = type(19, {}), f32 = type(22, {32}), u32 = type(21, {32, 0}), yes = type(20, {}), fn = type(33, {nothing});
        const uint32_t v4 = type(23, {f32, 4}), in4 = type(32, {1, v4}), out4 = type(32, {3, v4});
        const auto word = [&](uint32_t v) { return typed(types, 43, u32, {v}); };
        const auto num = [&](float v) { return typed(types, 43, f32, {rt_roles_spirv::detail::as_bits(v)}); };
        const uint32_t length = word(400), floats = type(28, {f32, length}), block = type(30, {floats}), ptr = type(32, {2, block}), at = type(32, {2, f32});
        const uint32_t c6 = typed(types, 59, ptr, {2});
        const uint32_t tint = typed(types, 59, in4, {1}), normals = typed(types, 59, in4, {1}), out = typed(types, 59, out4, {3});
        const uint32_t coord = k.frag_coord ? typed(types, 59, in4, {1}) : 0;
        const uint32_t image = k.sampled ? type(25, {f32, 1, 0, 0, 0, 1, 0}) : 0, of_image = k.sampled ? type(27, {image}) : 0;
        const uint32_t skin = k.sampled ? typed(types, 59, type(32, {0, of_image}), {0}) : 0, v2 = k.sampled ? type(23, {f32, 2}) : 0;
        if (skin) put(marks, 71, {skin, 34, 0}), put(marks, 71, {skin, 33, 1});
        const uint32_t w0 = word(0), w1 = word(1), w3 = word(3), half = num(0.5f), over_pi = num(0.318309886f), zero = num(0.0f), gone = num(0.8f);
        put(marks, 71, {floats, 6, 4}), put(marks, 72, {block, 0, 35, 0}), put(marks, 71, {block, 2});
        put(marks, 71, {c6, 34, 0}), put(marks, 71, {c6, 33, 0});
        put(marks, 71, {tint, 30, 0}), put(marks, 71, {normals, 30, 1}), put(marks, 71, {out, 30, 0});
        if (coord) put(marks, 71, {coord, 11, 15});
        put(names, 5, {c6, 0x3663});   // ("c6")

        const uint32_t entry = next++, header = next++, body = next++, next_one = next++, after = next++;
        const auto e = [&](uint32_t op, uint32_t of, std::initializer_list<uint32_t> w) { return typed(code, op, of, w); };
        const auto fma = [&](uint32_t a, uint32_t b, uint32_t c) { return e(12, f32, {glsl, FMA, a, b, c}); };
        const auto mul = [&](uint32_t a, uint32_t b) { return e(133, f32, {a, b}); };
        const auto c6_word = [&](uint32_t v) { return e(61, f32, {e(65, at, {c6, w0, word(v)})}); };
        put(code, 54, {nothing, main, 0, fn}), put(code, 248, {entry});
        const uint32_t given = e(61, v4, {tint}), n = e(61, v4, {normals});
        const uint32_t t = skin ? e(87, v4, {e(61, of_image, {skin}), e(79, v2, {given, given, 0, 1})}) : given;
        for (uint32_t c = 0; c < 3; c++) colour[c] = k.colour_known ? mul(e(81, f32, {t, k.order[c]}), gone) : gone;
        const uint32_t raw[3] = {e(81, f32, {n, 0}), e(81, f32, {n, 1}), e(81, f32, {n, 2})};
        const uint32_t to_one = e(12, f32, {glsl, INVERSESQRT, fma(raw[2], raw[2], fma(raw[0], raw[0], mul(raw[1], raw[1])))});
        for (uint32_t c = 0; c < 3; c++) normal[c] = mul(raw[c], to_one);
        const uint32_t rough = e(81, f32, {t, 3});
        a2 = mul(rough, rough);
        uint32_t from = entry;
        for (uint32_t c = 0; c < 3; c++) {
            if (c == 2 && k.apart) from = next++, put(code, 249, {from}), put(code, 248, {from});
            const uint32_t sky = c6_word(292 + k.order[c]), ground = c6_word(296 + k.order[c]);
            const uint32_t up = fma(k.hemisphere ? normal[1] : rough, half, half);
            const uint32_t hemi = k.hemisphere ? fma(up, e(129, f32, {sky, e(127, f32, {ground})}), ground) : mul(sky, up);
            ambient[c] = fma(raw[c], half, hemi);
            // (its product with the colour, that and a term more, that by another: each used once)
            for (int i = 0; c == 0 && i < k.early; i++)
                early.push_back(i == 0 ? mul(ambient[0], colour[0]) : i % 2 ? e(129, f32, {rough, early.back()}) : fma(half, early.back(), rough));
        }
        put(code, 249, {header}), put(code, 248, {header});
        // (the loop: phis with their back edge's ids known ahead)
        const uint32_t count = next++, more = next++;
        uint32_t diffuse[3], specular[3], diffuse_next[3], specular_next[3], carried[3];
        const auto phi = [&](uint32_t of, uint32_t id, uint32_t start, uint32_t back) { put(code, 245, {of, id, start, from, back, next_one}); };
        phi(u32, count, w0, more);
        for (uint32_t c = 0; c < 3; c++) diffuse[c] = next++, diffuse_next[c] = next++, phi(f32, diffuse[c], zero, diffuse_next[c]);
        for (uint32_t c = 0; c < 3; c++) specular[c] = next++, specular_next[c] = next++, phi(f32, specular[c], zero, specular_next[c]);
        for (uint32_t c = 0; c < 3; c++) {
            carried[c] = colour[c];
            if (k.phi) carried[c] = next++, phi(f32, carried[c], colour[c], carried[c]);
        }
        put(code, 246, {after, next_one, 0}), put(code, 249, {body}), put(code, 248, {body});
        const uint32_t each = e(112, f32, {count});   // (what differs from one light to the next)
        const auto facing = [&](uint32_t from) {   // (N . L, N . H: a direction of the light's each)
            uint32_t to[3];
            for (uint32_t c = 0; c < 3; c++) to[c] = mul(c6_word(from + c), each);
            return fma(normal[2], to[2], fma(normal[0], to[0], mul(normal[1], to[1])));
        };
        const uint32_t faces = facing(16), again = k.turned ? facing(24) : mul(faces, each);
        for (uint32_t c = 0; c < 3; c++) {
            const uint32_t sun = fma(c6_word(k.sun_tells ? 20 + k.order[c] : 30 + c), each, half);   // (the light's own colour, the sun's or a lamp's)
            const uint32_t lit = mul(sun, mul(each, faces));
            lit_by[c] = mul(carried[c], lit);
            put(code, 12, {f32, diffuse_next[c], glsl, FMA, lit_by[c], over_pi, diffuse[c]});
            put(code, 12, {f32, specular_next[c], glsl, FMA, mul(mul(sun, mul(each, again)), a2), over_pi, specular[c]});
        }
        put(code, 249, {next_one}), put(code, 248, {next_one});
        put(code, 128, {u32, more, count, w1});
        const uint32_t goes_on = e(176, yes, {more, w3});
        put(code, 250, {goes_on, header, after}), put(code, 248, {after});
        uint32_t end[3];
        for (uint32_t c = 0; c < 3; c++) {
            const uint32_t lights = e(129, f32, {diffuse_next[c], specular_next[c]});
            end[c] = c == 0 && k.early ? e(129, f32, {early.back(), lights}) : fma(ambient[c], k.ambient_tells ? colour[c] : e(129, f32, {colour[c], zero}), lights);
        }
        put(code, 62, {out, e(80, v4, {end[0], end[1], end[2], zero})});
        put(code, 253, {}), put(code, 56, {});

        put(head, 17, {1});
        head.insert(head.end(), {6u << 16 | 11, glsl, 0x4c534c47, 0x6474732e, 0x3035342e, 0});   // ("GLSL.std.450")
        put(head, 14, {0, 1});
        std::vector<uint32_t> ports{4, main, 0x6e69616d, 0, c6, tint, normals, out};
        if (coord) ports.push_back(coord);
        if (skin) ports.push_back(skin);
        head.push_back(static_cast<uint32_t>(ports.size() + 1) << 16 | 15), head.insert(head.end(), ports.begin(), ports.end());
        put(head, 16, {main, 7});
        std::vector<uint32_t> all{0x07230203, 0x00010600, 0, next, 0};
        for (const auto* part : {&head, &names, &marks, &types, &code}) all.insert(all.end(), part->begin(), part->end());
        return all;
    }
};

std::string write_words(const std::string& path, const std::vector<uint32_t>& w) {
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(w.data()), static_cast<std::streamsize>(w.size() * 4));
    return path;
}

/// How many operands name `id`, past the instruction that makes it
size_t uses(const std::vector<uint32_t>& w, uint32_t id) {
    size_t n = 0;
    for (size_t at = 5; at < w.size(); at += w[at] >> 16) {
        const auto shape = rt_refl_spirv::detail::shape_of(w[at] & 0xffff);
        rt_refl_spirv::detail::ids_of(&w[at], [&](uint32_t i) { n += w[at + i] == id && !(shape.result && i == static_cast<uint32_t>(shape.result)); });
    }
    return n;
}

/// Whether an instruction after the loop's merge, the picture's own, reads `id`
bool reads_last(const std::vector<uint32_t>& w, uint32_t id) {
    size_t merge = 0;
    bool reads = false, past = false;
    for (size_t at = 5; at < w.size(); at += w[at] >> 16) {
        const uint32_t op = w[at] & 0xffff;
        if (op == 246) merge = w[at + 1];
        if (op == 248 && w[at + 1] == merge) past = true;
        if (past) rt_refl_spirv::detail::ids_of(&w[at], [&](uint32_t i) { reads = reads || w[at + i] == id; });
    }
    return reads;
}

/// A patched module's straight-line code run for one pixel, to the loop: what each id is there. The place faces the sky; the noise is
/// even; every cell of the shelter map has `over` over the place's own height
struct Run {
    using V = std::array<float, 4>;
    coat_spirv::Block block{};
    float over = -1000.0f;
    std::unordered_map<uint32_t, V> is;

    explicit Run(const coat_spirv::Block& b, float over) : block(b), over(over) {}

    void operator()(const std::vector<uint32_t>& w) {
        std::unordered_map<uint32_t, uint32_t> binding, builtin, word, base;   // (word: an access chain's index, base its variable)
        std::unordered_map<uint32_t, uint32_t> storage;
        bool in = false;
        for (size_t at = 5; at < w.size(); at += w[at] >> 16) {
            const uint32_t* a = &w[at];
            const uint32_t op = a[0] & 0xffff, n = a[0] >> 16;
            const auto num = [&](uint32_t id) { return is[id][0]; };
            const auto each = [&](auto&& f) { V v{}; for (size_t i = 0; i < 4; i++) v[i] = f(i); return v; };
            const auto lane = [&](uint32_t k, size_t i) { return is[a[k]][i]; };
            switch (op) {
            case 71:
                if (a[2] == 33) binding[a[1]] = a[3];
                if (a[2] == 34 && a[3] != 0) storage[a[1]] = 1;   // (the coat's own set)
                if (a[2] == 11) builtin[a[1]] = a[3];
                break;
            case 43: is[a[2]].fill(std::bit_cast<float>(a[3])), word[a[2]] = a[3]; break;
            case 54: in = true; break;
            case 249: if (in && loops(w, a[1])) return; break;   // (OpBranch)
            case 65: base[a[2]] = a[3], word[a[2]] = word[a[n - 1]]; break;
            case 61: {
                const uint32_t from = a[3];
                if (const auto c = base.find(from); c != base.end()) {
                    if (storage.count(c->second)) std::memcpy(is[a[2]].data(), reinterpret_cast<const char*>(&block) + 16 * word[from], 16);
                    else is[a[2]].fill(0.25f + 0.01f * static_cast<float>(word[from] % 16));
                } else if (builtin.count(from)) is[a[2]] = {0.0f, 0.0f, 0.5f, 1.0f};
                else if (storage.count(from)) is[a[2]].fill(static_cast<float>(binding[from]));   // (an image: which)
                else is[a[2]] = {0.1f, 0.9f, 0.3f, 0.5f};
                break;
            }
            case 87: is[a[2]] = num(a[3]) == 2.0f ? V{0.5f, 0.5f, 0.5f, 1.0f} : V{0.1f, 0.2f, 0.3f, 0.4f}; break;   // (the noise; a texture)
            case 88: is[a[2]] = {over, -1000.0f, 1.0f, 0.0f}; break;
            case 96: is[a[2]].fill(over); break;
            case 124: is[a[2]] = is[a[3]]; break;
            case 127: is[a[2]] = each([&](size_t i) { return -lane(3, i); }); break;
            case 129: is[a[2]] = each([&](size_t i) { return lane(3, i) + lane(4, i); }); break;
            case 131: is[a[2]] = each([&](size_t i) { return lane(3, i) - lane(4, i); }); break;
            case 133: is[a[2]] = each([&](size_t i) { return lane(3, i) * lane(4, i); }); break;
            case 136: is[a[2]] = each([&](size_t i) { return lane(3, i) / lane(4, i); }); break;
            case 142: is[a[2]] = each([&](size_t i) { return lane(3, i) * num(a[4]); }); break;
            case 148: { float s = 0; for (size_t i = 0; i < 3; i++) s += lane(3, i) * lane(4, i); is[a[2]].fill(s); break; }
            case 79: { V v{}; for (uint32_t i = 5; i < n; i++) v[i - 5] = lane(3, a[i]); is[a[2]] = v; break; }
            case 80: { V v{}; for (uint32_t i = 3; i < n; i++) v[i - 3] = num(a[i]); is[a[2]] = v; break; }
            case 81: is[a[2]].fill(lane(3, a[4])); break;
            case 207: is[a[2]] = {1.0f, 0.0f, 0.0f, 0.0f}; break;
            case 208: is[a[2]] = {0.0f, 0.0f, 1.0f, 0.0f}; break;
            case 12: is[a[2]] = each([&](size_t i) {
                    const float x = lane(5, i), y = n > 6 ? lane(6, i) : 0, z = n > 7 ? lane(7, i) : 0;
                    const size_t j = (i + 1) % 3, k = (i + 2) % 3;
                    const float t = std::clamp((z - x) / (y - x), 0.0f, 1.0f);
                    switch (a[4]) {
                    case 4: return std::fabs(x);
                    case 8: return std::floor(x);
                    case 32: return 1.0f / std::sqrt(x);
                    case 40: return std::max(x, y);
                    case 43: return std::clamp(x, y, z);
                    case 46: return x + (y - x) * z;
                    case 49: return t * t * (3 - 2 * t);
                    case 50: return x * y + z;
                    case 68: return i < 3 ? lane(5, j) * lane(6, k) - lane(5, k) * lane(6, j) : 0.0f;
                    default: FAIL("an extended instruction the test does not know: ", a[4]); return 0.0f;
                    }
                }); break;
            default: if (in && op != 54 && op != 248) FAIL("an instruction the test does not know: ", op);
            }
        }
    }
    /// Whether the block of this label is a loop's header
    static bool loops(const std::vector<uint32_t>& w, uint32_t label) {
        bool in = false;
        for (size_t at = 5; at < w.size(); at += w[at] >> 16) {
            if ((w[at] & 0xffff) == 248) in = w[at + 1] == label;
            if (in && (w[at] & 0xffff) == 246) return true;
        }
        return false;
    }
    /// The colour the lights take of accumulator c
    float lit(const std::vector<uint32_t>& w, uint32_t product) {
        for (size_t at = 5; at < w.size(); at += w[at] >> 16)
            if ((w[at] & 0xffff) == 133 && w[at + 2] == product) return is.at(w[at + 3])[0];
        return -1.0f;
    }
};

}   // namespace

TEST_CASE("the lights take the coat's colour in the order of the game's own channels") {
    TempDir dir;
    coat_spirv::Block b{};
    b.across[0] = 0.001f, b.down[2] = 0.001f, b.corner[1] = -1.0f, b.corner[3] = 1.0f, b.across[3] = 1.0f / 128.0f;
    b.eye[0] = b.eye[2] = 64.0f, b.eye[1] = 2.0f;
    b.colour[0] = 0.6f, b.colour[1] = 0.7f, b.colour[2] = 0.9f, b.colour[3] = 0.65f;
    const uint32_t orders[3][3] = {{0, 1, 2}, {2, 0, 1}, {1, 0, 2}};
    enum { Sun, Samples, Ambient, Nothing };
    for (const auto& order : orders)
        for (const int tells : {Sun, Samples, Ambient, Nothing}) {
            CAPTURE(order[0]);
            CAPTURE(tells);
            Options k;
            std::copy(order, order + 3, k.order);
            k.sun_tells = tells == Sun, k.sampled = tells == Samples, k.ambient_tells = tells == Ambient;
            Lit lit;
            const std::vector<uint32_t> in = lit.made(k);
            REQUIRE(spirv_valid(write_words(dir / "in.spv", in), kLayout));
            std::vector<uint32_t> out;
            coat_spirv::Made made;
            REQUIRE(coat_spirv::patch(in, out, 1, {}, nullptr, &made));
            CHECK(made.ordered == (tells != Nothing));
            for (const float amount : {1.0f, 0.5f, 0.0f}) {
                CAPTURE(amount);
                b.corner[3] = amount;
                Run open(b, -1000.0f), roofed(b, 9.0f);
                open(out), roofed(out);
                for (int c = 0; c < 3; c++) {
                    CAPTURE(c);
                    const float own = open.is.at(lit.colour[c])[0], coat = b.colour[tells == Nothing ? 3 : order[c]];
                    CHECK(open.lit(out, lit.lit_by[c]) == doctest::Approx(own + (coat - own) * amount).epsilon(1e-4));
                    CHECK(roofed.lit(out, lit.lit_by[c]) == doctest::Approx(own).epsilon(1e-4));   // (under a roof: the game's)
                }
            }
        }
}

TEST_CASE("a lit module takes the coat and stays valid") {
    TempDir dir;
    for (int kind = 0; kind < 16; kind++) {
        CAPTURE(kind);
        Options k;
        k.frag_coord = kind & 1, k.phi = kind & 2, k.turned = !(kind & 4);
        Lit lit;
        const std::vector<uint32_t> in = lit.made(k);
        REQUIRE(spirv_valid(write_words(dir / "in.spv", in), kLayout));
        std::vector<uint32_t> out;
        const char* why = "";
        coat_spirv::Made made;
        const bool patched = coat_spirv::patch(in, out, 1 + kind % 3, kind & 8 ? coat_spirv::plants() : coat_spirv::Look{}, &why, &made);
        REQUIRE_MESSAGE(patched, std::string(why));
        CHECK(spirv_valid(write_words(dir / "out.spv", out), kLayout));
        CHECK(made.ambient);
        CHECK(made.normal == (k.turned && !(kind & 8)));   // (a plant keeps its cards' normals)
        // (each value has no reader left but the coat's own)
        for (int c = 0; c < 3; c++) {
            CAPTURE(c);
            CHECK(uses(out, lit.colour[c]) == 1);
            CHECK(uses(out, lit.ambient[c]) < uses(in, lit.ambient[c]) + 3);
        }
        CHECK(uses(out, lit.a2) == 1);
        if (made.normal) CHECK(uses(out, lit.normal[0]) == 1);
        else CHECK(uses(out, lit.normal[0]) == uses(in, lit.normal[0]));
    }
}

TEST_CASE("the ambient's three channels lose their hue together, however the compiler mixed their code") {
    TempDir dir;
    for (int kind = 1; kind < 12; kind++) {
        CAPTURE(kind);
        Options k;
        k.early = kind % 6, k.apart = kind >= 6;
        Lit lit;
        const std::vector<uint32_t> in = lit.made(k);
        REQUIRE(spirv_valid(write_words(dir / "in.spv", in), kLayout));
        std::vector<uint32_t> out;
        coat_spirv::Made made;
        REQUIRE(coat_spirv::patch(in, out, 1, {}, nullptr, &made));
        CHECK(spirv_valid(write_words(dir / "out.spv", out), kLayout));
        // (four in a line are followed; with more all three keep theirs)
        CHECK(made.ambient == (k.early <= 4));
        // (what was made of the first channel early: read by the next of the line and by the coat's own, by nothing of the game's after)
        for (size_t i = 0; i < lit.early.size(); i++) {
            CAPTURE(i);
            CHECK(uses(out, lit.early[i]) == (made.ambient && i + 1 < lit.early.size() ? 2 : 1));
        }
        const uint32_t end = lit.early.empty() ? lit.ambient[0] : lit.early.back();
        CHECK(reads_last(out, end) == !made.ambient);
    }
}

TEST_CASE("the traced light goes in after the coat, and the coat's set is numbered last") {
    TempDir dir;
    for (int early = 0; early < 4; early++) {
        CAPTURE(early);
        Options k;
        k.early = early;
        const std::vector<uint32_t> in = Lit().made(k);
        std::vector<uint32_t> coat, both;
        coat_spirv::Made made;
        REQUIRE(coat_spirv::patch(in, coat, 0xffff, {}, nullptr, &made));
        CHECK(made.ambient);
        REQUIRE(rt_gi_spirv::patch(coat, both));
        coat_spirv::set_number(both, 0xffff, 2);
        CHECK(spirv_valid(write_words(dir / "both.spv", both), kLayout));
        size_t sets[3] = {};
        for (size_t at = 5; at < both.size(); at += both[at] >> 16)
            if ((both[at] & 0xffff) == 71 && both[at + 2] == 34) {
                REQUIRE(both[at + 3] < 3);
                sets[both[at + 3]]++;
            }
        CHECK(sets[0] == 1);   // (the program's own)
        CHECK(sets[1] == 2);   // (the light's two images)
        CHECK(sets[2] == coat_spirv::kBindings);
    }
}

TEST_CASE("a module without what the coat needs is left as it was") {
    for (const bool colour : {false, true}) {
        CAPTURE(colour);
        Options k;
        k.colour_known = colour, k.hemisphere = !colour;
        std::vector<uint32_t> out{7};
        const char* why = "";
        CHECK_FALSE(coat_spirv::patch(Lit().made(k), out, 1, {}, &why));
        CHECK(std::string(why) == (colour ? "no normal" : "no base colour"));
        CHECK(out == std::vector<uint32_t>{7});
    }
    std::vector<uint32_t> out;
    CHECK_FALSE(coat_spirv::patch({}, out, 1, {}));
    CHECK_FALSE(coat_spirv::patch({0x07230203, 0x00010600, 0, 1, 0}, out, 1, {}));
}
