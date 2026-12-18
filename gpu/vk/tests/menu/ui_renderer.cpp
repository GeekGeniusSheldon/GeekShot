// UI's drawer (gpu/vk/vk_ui.cpp, docs/dev/reference/ui-draw-list.md): ui_draw.h's C twins hold the Rust twins' sizes (as
// C in ui_draw_c.c, as C++ here), and the wiring of the draw, the cursor shapes and the pop-out windows on both hosts.
#include "check.h"
#include "gpu/vk/ui_draw.h"
#include "menu_sources.h"
#include "src_rules.h"
#include "vk_host.h"
#include <algorithm>
#include <regex>
static_assert(MKW_UI_VERSION == 19u, "draw.rs VERSION");
extern "C" int ui_on_top_run(void);
extern "C" int ui_pop_size_run(void);

static std::string from_to(const std::string& s, const std::string& a, const std::string& b) {
    const size_t i = src_at(s, a), j = s.find(b, i);
    return s.substr(i, j == std::string::npos ? std::string::npos : j - i);
}

TEST_CASE("ui_draw.h's numbers are draw.rs's") {
    const std::string draw = read_repo_file("game/crates/ui/src/draw.rs"), header = read_repo_file("gpu/vk/ui_draw.h");
    const std::string version = "pub const VERSION: u32 = " + std::to_string(MKW_UI_VERSION) + ";";
    CHECK_MESSAGE(src_has(draw, version.c_str()), "not in draw.rs: ", version);
    src_has_all(draw, {"size_of::<Quad>(), 112", "size_of::<Vertex>(), 24", "size_of::<Clip>(), 48", "size_of::<Batch>(), 20",
                       "size_of::<Page>(), 48", "size_of::<Image>(), 24", "size_of::<crate::input::PopoutC>(), 32", "size_of::<crate::input::PopoutAskC>(), 56",
                       "size_of::<FrameC>(), 24 + 9 * 8 + 10 * 4 + 8 + 8", "offset_of!(FrameC, pause_display), 144"});
    src_has_all(header, {"sizeof(MkwUiFrame) == 152", "#define MKW_UI_QUAD_SHAPE 0u", "sizeof(MkwUiPopoutIn) == 32 && offsetof(MkwUiPopoutIn, size) == 16 && offsetof(MkwUiPopoutIn, size_gen) == 24", "sizeof(MkwUiPopoutAsk) == 56", "#define MKW_UI_QUAD_SHADOW 1u",
                         "#define MKW_UI_QUAD_MASK 2u", "#define MKW_UI_QUAD_IMAGE 3u", "#define MKW_UI_QUAD_GRADIENT 4u"});
}

TEST_CASE("the draw's wiring") {
    const std::string ui = read_repo_file("gpu/vk/vk_ui.cpp");
    const std::string tick = src_block(ui, "void ui_tick() {"), draw = src_block(ui, "static void draw_ui(paint::List* dl, const Vec4* shot) {");
    for (const std::string* body : {&tick, &draw}) {   // (nothing with a host that has no UI: the first line)
        const size_t nl = body->find('\n') + 1;
        CHECK(body->substr(body->find_first_not_of(" ", nl), 13) == "if (!usable()");
    }
    src_has_all(src_block(ui, "void take_textures(const MkwUiFrame& f) {"),
                {"(int)p.dirty[0], (int)p.dirty[1], (int)p.dirty[2], (int)p.dirty[3], p.pixels", "if (!im.fresh || !im.rgba) continue;"});
    src_has_all(draw, {"if (!f->same || f->serial != serial_taken)", "&& (!closed || !debug)))", "debug_hosted.load(",
                       "stray_hosted > 2 && !stray_logged"});
    src_lacks(draw, {"AddRect", "PathFill"});
    CHECK(src_has(ui, "debug_hosted.store((shell & MKW_UI_SHELL_DEBUG) != 0"));
    src_lacks(ui, {"vkCmd", "VkPipeline"});
    std::string end = draw.substr(0, draw.rfind('}'));
    end.erase(end.find_last_not_of(" \n") + 1);
    // (the game's page drawn last, then the runs it did not draw let go)
    const std::string tail = "if (ui_modal() && ui_hosted()) draw_hosted(dl, f);\n    runs.end();";
    CHECK(end.size() >= tail.size());
    CHECK(end.substr(end.size() - tail.size()) == tail);
    const std::string menu = renderer_text();
    const std::string record = src_block(menu, "void record_overlays(");
    CHECK(src_has(record, "!start && !ui_has && !test) {"));
    src_in_order(record, {"ui::idle();", "if (!ui::begin(w, h)) return;", "ui_draw(ui::frame_list());", "draw_test_context(w, h);"});
    const std::string rt = src_block(menu, "void renderer_tick() {");
    CHECK(rt.substr(rt.find_first_not_of(" \n", rt.find('{') + 1), 10) == "ui_tick();");
    const std::string api = read_repo_file("gpu/vk/vk_api.h"), backend = read_repo_file("host/rx_backend.c");
    const auto members = host_members(api);
    CHECK(in_order(members, {"game_world_models", "ui_present", "ui_theme", "ui_font"}));
    CHECK(in_order(members, {"engine_text", "text_compose", "text_area", "clipboard_put"}));
    CHECK(in_order(members, {"builder_bug_report", "cursor"}));
    CHECK(in_order(members, {"game_texture_replacements_generation", "popouts_able", "popouts", "popout_show"}));
    const auto table = host_table(backend);
    for (auto [m, f] : {std::pair{"ui_present", "game_ui_present"}, {"ui_theme", "game_ui_theme"}, {"ui_font", "game_ui_font"},
                        {"engine_text", "game_engine_text"}, {"text_compose", "host_text_compose"}, {"text_area", "host_text_area"},
                        {"clipboard_put", "host_clipboard_put"}}) {
        CAPTURE(m);
        CHECK(table.count(m) == 1);
        if (table.count(m)) CHECK(table.at(m) == f);
    }
    for (bool windows : {true, false}) {
        auto t = host_table(backend, windows);
        CAPTURE(windows);
        CHECK(t["cursor"] == "hos_display_cursor");
        CHECK(t["popouts_able"] == "hos_display_popouts_able");
        CHECK(t["popouts"] == "hos_display_popouts");
        CHECK(t["popout_show"] == "hos_display_popout_show");
    }
    src_has_all(read_repo_file("game/game.h"), {"const struct MkwUiFrame *game_ui_present(", "void game_ui_theme(int theme);",
                                                "void game_ui_font(const uint8_t *data, size_t len);"});
}

TEST_CASE("the cursor shapes") {
    const std::string header = read_repo_file("gpu/vk/ui_draw.h"), rust = read_repo_file("game/crates/ui/src/input.rs");
    const std::string cursor = rust.substr(src_at(rust, "pub mod cursor {"));
    std::vector<std::pair<int, std::string>> shapes;
    static const std::regex def(R"(#define MKW_UI_CURSOR_(\w+) (\d+)u)");
    for (std::sregex_iterator i(header.begin(), header.end(), def), e; i != e; ++i) {
        CHECK(src_has(cursor, "pub const " + (*i)[1].str() + ": u32 = " + (*i)[2].str() + ";"));
        shapes.emplace_back(std::stoi((*i)[2]), (*i)[1]);
    }
    CHECK(shapes.size() == 10);
    std::sort(shapes.begin(), shapes.end());
    CHECK(src_has(src_block(read_repo_file("gpu/vk/vk_ui.cpp"), "void ui_tick() {"),
                  "if (out.cursor != cursor_told && host->cursor) host->cursor(cursor_told = out.cursor);"));
    const std::map<std::string, std::pair<int, const char*>> of = {   // (SDL's system cursor, Windows' IDC_*)
        {"DEFAULT", {0, "IDC_ARROW"}}, {"POINTER", {11, "IDC_HAND"}}, {"TEXT", {1, "IDC_IBEAM"}}, {"NOT_ALLOWED", {10, "IDC_NO"}},
        {"EW_RESIZE", {7, "IDC_SIZEWE"}}, {"NS_RESIZE", {8, "IDC_SIZENS"}}, {"NWSE_RESIZE", {5, "IDC_SIZENWSE"}},
        {"MOVE", {9, "IDC_SIZEALL"}}, {"CROSSHAIR", {3, "IDC_CROSS"}}};
    std::string sdl_want = "{", idc_want;
    for (auto& [v, name] : shapes) {
        if (name == "NONE") continue;   // (no system cursor: hidden, below)
        REQUIRE(of.count(name));
        sdl_want += (sdl_want.size() > 1 ? ", " : "") + std::to_string(of.at(name).first);
        idc_want += std::string(of.at(name).second) + " ";
    }
    const std::string shape = repo_block("host/hos_sdl.c", "void hos_sdl_cursor_shape(int shape) {");
    src_has_all(shape, {(sdl_want + "}").c_str(), "if (!made[shape]) made[shape] =", "SetCursor)(made[shape])"});
    src_has_all(repo_block("host/posix/display_sdl.c", "static void cursor_apply(void) {"),
                {"__atomic_load_n(&cursor_wanted, __ATOMIC_ACQUIRE) == 9;", "hide || __atomic_load_n(&mouse_captured, __ATOMIC_RELAXED) ?\n                      0 :", "if (shape != cursor_shape_set)"});
    const std::string win = read_repo_file("host/display.c");
    const std::string cof = src_block(win, "static HCURSOR cursor_of(LONG shape) {");
    std::string idc_got;
    const std::string list = cof.substr(0, cof.find("};"));
    static const std::regex idc(R"(IDC_\w+)");
    for (std::sregex_iterator i(list.begin(), list.end(), idc), e; i != e; ++i) idc_got += i->str() + " ";
    CHECK(idc_got == idc_want);
    CHECK(src_has(cof, "if (!loaded[shape]) loaded[shape] = LoadCursor("));
    CHECK(src_has(cof, "if (shape == 9) return NULL;"));   // (NONE: the pointer hidden)
    src_in_order(from_to(win, "case WM_SETCURSOR:", "case WM_MOVE:"), {"SetCursor(NULL);", "SetCursor(cursor_of(cursor_shape));"});
}

TEST_CASE("the pop-out windows") {
    const std::string ui = read_repo_file("gpu/vk/vk_ui.cpp");
    src_has_all(src_block(ui, "void ui_tick() {"), {"!dev.offscreen && host->popouts",
        "if (pop_host && host->popouts_able()) in.flags |= MKW_UI_IN_POPOUTS;", "in.pointer_in = pop_ptr->key;",
        "in.focus_in = pop_focus ? pop_focus->key : 0;"});
    const std::string draw = src_block(ui, "static void draw_ui(paint::List* dl, const Vec4* shot) {");
    const size_t pop = src_at(draw, "if (g.kind == MKW_UI_ROOT_POPOUT) {");
    CHECK(pop < draw.find("draw_batches(dl, f, g.first, g.count);"));
    CHECK(src_has(draw.substr(pop, 120), "if (draw_popouts) draw_popout(f, g);"));
    CHECK(src_has(draw, "const bool draw_popouts = !shot;"));
    CHECK(src_has(ui, "draw_ui(dl, nullptr);"));
    CHECK(src_has(src_block(ui, "void ui_draw_capture("), "draw_ui(dl, &shot);"));
    const std::string paint = read_repo_file("gpu/vk/vk_paint.cpp");
    src_has_all(paint, {"constexpr int kPopReads = kPresentSlotsMax + 1;", "reads[kPopReads];",
                        "r->at = presents, r->w = p.w, r->h = p.h, r->fence = pop_fence;"});
    src_has_all(src_block(paint, "void popouts_collect(void (*show)(uint64_t, const void*, uint32_t, uint32_t, uint32_t)) {"),
                {"if (r.fence && vkWaitForFences(dev.device, 1, &r.fence, VK_TRUE, 0) == VK_SUCCESS) r.fence = VK_NULL_HANDLE;",
                 "if (!r.fence && (!newest || r.at > newest->at)) newest = &r;", "if (newest->at > p.shown_at) {"});
    CHECK(src_has(src_block(paint, "void popouts_fence_done(VkFence fence) {"), "if (r.at >= 0 && r.fence == fence) r.fence = VK_NULL_HANDLE;"));
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp");
    src_in_order(replay, {"    ui::popouts_fence_done(f.done);", "vkResetFences(dev.device, 1, &f.done)"});
    CHECK(src_has(replay, "    ui::popouts_fence(f.done);"));

    const std::string sdl = read_repo_file("host/posix/display_sdl.c");
    src_in_order(src_block(sdl, "void hos_display_loop(void) {"), {"if (popout_event(&e)) continue;", "case HOS_SDL_EV_CLOSE:"});
    CHECK(src_has(src_block(sdl, "int hos_display_popouts_able(void) {"), "GAMESCOPE_WAYLAND_DISPLAY"));
    const std::string ev = src_block(sdl, "static int popout_event(const HosSdlEvent *e) {");
    src_in_order(ev, {"if (focus_moved) pop_focus_publish();", "if (focus_moved) hos_background_focus_changed();"});
    CHECK(src_has(src_block(sdl, "static void pop_focus_publish(void) {"), "hos_posix_window[4]"));
    src_has_all(repo_block("host/posix/win32_posix.c", "HWND GetForegroundWindow(void) {"), {"window_state()[0]", "window_state()[4]"});
    const std::string turn = src_block(sdl, "static void popouts_turn(void) {");
    const std::string taken = from_to(turn, "pop_take(p, &pw, &ph)", "ReleaseSRWLockExclusive(&pop_lock);");
    CHECK(src_has(taken, "p->shown = 1;"));
    src_lacks(taken, {"malloc", "memcpy"});
    CHECK(src_has(turn, "free(p->pix), free(p->spare);"));
    const std::string exposed = from_to(ev, "case HOS_SDL_EV_EXPOSED:", "break;");
    CHECK(src_has(exposed, "pop_expose(p);"));
    CHECK(!src_has(exposed, "if (p->pix) p->fresh = 1;"));
    src_has_all(ev, {"(e->key == 'v' && (e->mod & 0xC0)) || (e->scancode == 73 && (e->mod & 3))", "pop_text_utf8(&pops[i], t, 1);"});
    CHECK(src_has(src_block(sdl, "static void pop_text_utf8("), "if (first_line && (c == '\\n' || c == '\\r')) break;"));
    // (version 108: the player resizes a pop-out's system window: its edges and the desktop's own ways, the size to UI,
    //  laid out at and asked back; UI's asks that lag the player's resize never size it back)
    src_has_all(repo_block("host/hos_sdl.c", "void *hos_sdl_popout_window(const char *title, int width, int height, int x, int y) {"),
                {"WIN_BORDERLESS | WIN_RESIZABLE | WIN_HIGH_DENSITY | WIN_HIDDEN"});
    src_has_all(from_to(ev, "case HOS_SDL_EV_RESIZED:", "break;"), {"hos_sdl_window_size(p->w, &uw, &uh);", "pop_size_now(&p->sz, uw, uh,"});
    src_has_all(src_block(sdl, "static int pop_hit(void *w, int x, int y, void *data) {"),
                {"hit = pop_edge(x, y, p->sz.units_w, p->sz.units_h);", "if (hit == HOS_SDL_HIT_NORMAL && x >= p->drag[0] * k"});
    src_has_all(turn, {"resize = pop_size_ask(&p->sz, uw, uh, p->size_gen, (uint32_t)GetTickCount());", "if (least) hos_sdl_set_window_min_size(w, mw, mh);",
                       "pop_size_made(&p->sz, uw > 0 ? uw : 1, uh > 0 ? uh : 1, (uint32_t)GetTickCount());", "hos_sdl_window_hit_test(nw, pop_hit, NULL);"});
    src_lacks(turn, {"p->units_w = uw"});
    CHECK(src_has(src_block(sdl, "int hos_display_popouts(const struct MkwUiPopoutAsk *want, uint32_t nwant, MkwVkPopout *got, uint32_t max) {"),
                  "g->size[0] = p->sz.user[0], g->size[1] = p->sz.user[1], g->size_gen = p->sz.gen;"));
    CHECK(src_has(src_block(sdl, "int hos_display_popouts(const struct MkwUiPopoutAsk *want, uint32_t nwant, MkwVkPopout *got, uint32_t max) {"),
                  "if (p->size_gen != want[a].size_gen) p->size_gen = want[a].size_gen, sync = 1;"));
    CHECK(src_has(src_block(ui, "void ui_tick() {"), "pop_in[npop_in++] = MkwUiPopoutIn{g.key, g.scale, g.close, {g.size[0], g.size[1]}, g.size_gen};"));
    CHECK(ui_pop_size_run() == 0);

    const std::string win = read_repo_file("host/display.c");
    const std::string proc = src_block(win, "static LRESULT CALLBACK pop_wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {");
    const std::string show = src_block(win, "void hos_display_popout_show(uint64_t key, const void *bgra, uint32_t w, uint32_t h, uint32_t stride) {");
    src_in_order(show, {"if (to && !PostMessageW(to, WM_APP + 18, 0, 0)) {", "if (p) p->fresh = 0;"});
    const std::string pp = src_block(win, "static void pop_paint(HWND w) {");
    const std::string held = from_to(pp, "AcquireSRWLockExclusive(&pop_lock);", "ReleaseSRWLockExclusive(&pop_lock);");
    CHECK(src_has(held, "pic = pop_take(p, &pw, &ph);"));
    CHECK(!src_has(held, "for (size_t i = 0"));
    src_has_all(pp, {"const uint8_t *s = pic;", "pop_dib(p, mem, pw, ph)"});
    const std::string sync = src_block(win, "static void popouts_sync(void) {");
    src_has_all(sync, {"free(p->pix), free(p->spare);", "if (p->dib) DeleteObject(p->dib);"});
    CHECK(src_has(proc, "p->close = 1"));
    CHECK(!src_has(proc, "hos_window_closed_exit"));
    src_in_order(proc, {"clipboard_line(w, paste, MKW_VK_POPOUT_TEXT)", "p->text[p->ntext++] = paste[i];"});
}

TEST_CASE("a window's popOutOnTop") {
    const std::string header = read_repo_file("gpu/vk/ui_draw.h"), rust = read_repo_file("game/crates/ui/src/input.rs");
    src_has_all(header, {"#define MKW_UI_POPOUT_ON_TOP 1u", "uint32_t ntitle;\n    uint32_t flags;", "offsetof(MkwUiPopoutAsk, flags) == 44"});
    src_has_all(rust, {"pub const ON_TOP: u32 = 1;", "flags: if self.on_top { popout::ON_TOP } else { 0 },"});
    CHECK(src_has(read_repo_file("game/crates/ui/src/draw.rs"), "assert_eq!(std::mem::offset_of!(crate::input::PopoutAskC, flags), 44);"));
    const char* asks_fn = "int hos_display_popouts(const struct MkwUiPopoutAsk *want, uint32_t nwant, MkwVkPopout *got, uint32_t max) {";
    const std::string win = read_repo_file("host/display.c"), asks = src_block(win, asks_fn);
    src_has_all(asks, {"const int top = (want[a].flags & MKW_UI_POPOUT_ON_TOP) != 0;",
                       "if (p->on_top != top) p->on_top = top, p->top_tries = 0, p->top_gen++, sync = 1;", "if (sync) pop_sync_asked = 1;",
                       "const int post = pop_sync_asked && !pop_sync_queued && hwnd;", "if (post && !PostMessageA(hwnd, WM_APP + 17, 0, 0)) {",
                       "pop_sync_queued = 0;"});
    const std::string sync = src_block(win, "static void popouts_sync(void) {");
    const size_t ok = src_at(sync, "if (ok) p->topped = top;");
    src_in_order(sync, {"pop_sync_asked = pop_sync_queued = 0;", "for (int i = 0; i < POP_MAX; i++) {"});
    CHECK(sync.find("SetWindowPos(made, top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);") < ok);
    CHECK(src_has(sync.substr(ok > 200 ? ok - 200 : 0, 200), "if (p->w == made) {"));
    CHECK(src_has(sync.substr(ok > 400 ? ok - 400 : 0, 400), "GetLastError()"));
    src_has_all(sync, {"(top ? WS_EX_TOPMOST : 0)", "retop = p->topped != top && p->top_tries < POP_TOP_TRIES;",
                       "const uint32_t top_gen = p->top_gen;", "if (p->top_gen == top_gen) {", "else tries = ++p->top_tries;",
                       "if (p->topped != p->on_top && p->top_tries < POP_TOP_TRIES) pop_sync_asked = 1;", "p->w = nw, p->topped = top;"});
    src_lacks(sync, {"if (p->w == made && p->on_top == top)", "if (p->on_top == top) {"});
    const std::string sdl = read_repo_file("host/posix/display_sdl.c");
    src_has_all(src_block(sdl, asks_fn), {"const int top = (want[a].flags & MKW_UI_POPOUT_ON_TOP) != 0;", "pop_top_ask(&p->top, top);"});
    const std::string turn = src_block(sdl, "static void popouts_turn(void) {");
    src_in_order(turn, {"const int got = hos_sdl_window_on_top(w, top);", "if (first) hos_sdl_show_window(w);"});
    src_has_all(turn, {"retop = pop_top_take(&p->top, &top, &top_gen, &top_was);", "if (p->w == w) tries = pop_top_refused(&p->top, top_gen, top_was);",
                       "if (got < 0 && top && !unasked_said)", "else if (!got)"});
    CHECK(!src_has(from_to(turn, "const int got = hos_sdl_window_on_top(w, top);", "else if (!got)"), "hos_sdl_error()"));
    CHECK(src_has(read_repo_file("host/hos_sdl.c"), "*(FARPROC *)&f.SetWindowAlwaysOnTop = GetProcAddress(m, \"SDL_SetWindowAlwaysOnTop\");"));
    CHECK(ui_on_top_run() == 0);   // (hos_sdl_window_on_top on SDL2 and SDL3 stand-ins, and pop_top_*)
}
