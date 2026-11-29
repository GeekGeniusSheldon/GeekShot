// The Insert menu's languages (vk_menu_i18n.cpp): its English texts as written in vk_menu.cpp, shown in the language the Menu
// language row picks (Auto: the game's own language). The tables are menu_i18n.h's. ui::text, ui::para,
// ui::size_of and ui::spaced (vk_ui.h) look every text up, so a row, a value or a help line is drawn translated without its
// own call; a text the table does not have is drawn as it is.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace mkwvk::i18n {

/// The language now: an index into menu_i18n::kLangs (0 English)
int lang_now();
/// Its code ("pt-BR", "ja", "en")
const char* lang_code();
/// The plural form a count takes in it: 0 one, 1 more than one, 2 many (Russian and Polish only: 5 and up, 11 to 14, ...)
int plural(int n);
/// The Menu language row's choices: 0 Auto, then each of menu_i18n::kLangs by its own name
int lang_count();
const char* lang_name(int index);
/// The language the game runs in, e.g. "pt-BR", read once as host/nn_applet.c reads it: HOS_LANGUAGE, else the settings'
/// game_language (the player's choice, or the build's language), else a language.txt a build from before left (its first line
/// that is not blank or a comment and names a language the game has), any case, "en-US" when none does. The menu's Auto
/// follows it until the next start
const std::string& game_language();

/// The game's languages, as longshot-builder LANGUAGES lists them (game_language='s codes), each by its own name
int game_lang_count();
const char* game_lang_code(int index);
const char* game_lang_name(int index);
/// The index of the game's language at its next start (the settings', else a leftover language.txt's; the one it runs in until a
/// change), 0 (English (US)) when it is none of them
int game_lang_index();
/// The player's choice of language set to that one: the settings' game_language at their next save (game_language_choice,
/// vk_menu.cpp save), which the game reads at its next start, so an update or a rebuild keeps it.
/// False for an index that is not a language. The menu's Auto stays on game_language() until the restart
bool set_game_language(int index);
/// The settings' game_language= to write: the player's choice (the settings' at the start, or set_game_language's since), or
/// nullptr while there is none (no line is written)
const char* game_language_choice();
/// Whether the settings file holds the player's choice as its game_language= (read back from the file after a save: a save
/// that could not write it, a read-only file or a full disk, leaves the line it had)
bool game_language_saved();
/// The player's choice put back to `code` ("": none), after a save that did not keep a new one
void game_language_restore(const std::string& code);
/// The languages' names the Game language and Menu language rows showed (game_lang_name, lang_name) since the last call, as
/// {code, name}: those with letters past Latin (Русский, 日本語, 한국어, 简体中文 ...), each once. vk_imgui.cpp merges in a font
/// of their letters when the menu's fonts lack them, whatever language the menu is in
std::vector<std::pair<std::string, std::string>> names_shown_since();

/// A text as the menu shows it: s itself in English or when the table lacks it, else its translation. A text made from one
/// of the table's printf formats ("%d of %d") is translated through it. The pointer stays good for the process's life
const char* tr(const char* s);
std::string tr_text(const std::string& s);

}  // namespace mkwvk::i18n
