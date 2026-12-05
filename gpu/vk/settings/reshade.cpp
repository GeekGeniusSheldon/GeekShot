#include "settings/caps_name.h"   // (a name cut on a UTF-8 character's boundary)
#include "settings/module.h"
#include "reshade/fx_packs.h"

#include "reshade/fx_runtime.h"
#include "settings/settings_apply.h"

namespace mkwvk {
namespace {

// (the User preset file row: 1 + its file's place in user_names, 0 none. The file itself is reshade/selected.txt, the
// runtime's: this number only places the row on it, filled from that file when the row is first shown, so the line save()
// writes for it is never what the row shows)
int user_pick = 0;

std::vector<std::string> user_names;
bool user_listed = false;   // (user_names read: at the row's first showing, then again by each Rescan)

void list_user_presets() {
    user_names = reshade::user_presets();
    const auto current = std::ranges::find(user_names, reshade::user_selection());
    user_pick = current == user_names.end() ? 0 : static_cast<int>(current - user_names.begin()) + 1;
    user_listed = true;
}

void scan_presets() {
    list_user_presets();
    if (opts.reshade == reshade::user_preset) reshade::select(reshade::user_preset);
}

void user_picked(int choice) {
    if (choice > 0 && static_cast<size_t>(choice) <= user_names.size()) {
        reshade::select_user(user_names[choice - 1]);
        if (opts.reshade == reshade::user_preset) reshade::select(reshade::user_preset);
    }
}


}  // namespace

// (#2434: the preset, then the user's file, from the game's snapshot, in that order as the rows had them)
ON_SETTINGS(reshade, "reshade_preset", "reshade_user_pick") {
    // (the presets installed, and the user's file a place in the files listed now: the renderer's lists)
    if (take_setting(opts.reshade, std::clamp(now.reshade_preset, 0, reshade::packs()->last())))
        reshade::select(opts.reshade);
    if (take_setting(user_pick, std::clamp(now.reshade_user_pick, 0, static_cast<int>(user_names.size())))) user_picked(user_pick);
}

// (#2434: its buttons by their keys, apart from the rows: the game's typed press)
RENDERER_ACTION(reshade_rescan, "reshade_rescan", false) { scan_presets(); }

/// The User preset file's files, in its order, for the capabilities
void caps_reshade(LsCapabilities* out) {
    if (!user_listed) list_user_presets();
    out->n_reshade_files = 0;
    for (const std::string& n : user_names) {
        if (out->n_reshade_files >= LS_CAPS_LIST) break;
        caps_name(out->reshade_files[out->n_reshade_files++], LS_CAPS_NAME_BYTES, n.c_str());
    }
}

}  // namespace mkwvk
