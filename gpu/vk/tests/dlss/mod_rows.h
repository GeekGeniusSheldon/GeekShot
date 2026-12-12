// A mod's settings rows and the menu's strings files, read as text for the DLSS checks that pin a row's declaration: a
// [[settings]] table by its id, a key's line, an array's lines, and a JSON strings file's value for a key.
#pragma once
#include "source_text.h"
#include <string>

// A [[settings]] table of a mod.toml, by its id: from its id line to the next table ("" and a failed CHECK without it)
inline std::string mod_setting(const std::string& toml, const std::string& id) {
    const size_t at = src_at(toml, "\nid = \"" + id + "\"\n");
    if (at == std::string::npos) return "";
    const size_t end = toml.find("\n[[", at);
    return toml.substr(at, end == std::string::npos ? std::string::npos : end - at);
}

// A key's value, to its line's end ("" when the table has no such key)
inline std::string toml_line(const std::string& table, const std::string& key) {
    const size_t at = table.find("\n" + key + " = ");
    if (at == std::string::npos) return "";
    const size_t from = at + key.size() + 4;
    return table.substr(from, table.find('\n', from) - from);
}

// An array written over several lines: from its key to its closing "]" line
inline std::string toml_array(const std::string& table, const std::string& key) {
    const size_t at = src_at(table, "\n" + key + " = [");
    if (at == std::string::npos) return "";
    return table.substr(at, table.find("\n]", at) - at);
}

// A strings file's value for a key, as written (escapes kept); "" when the key is not there
inline std::string json_value(const std::string& json, const std::string& key) {
    const std::string k = "\"" + key + "\"";
    size_t at = json.find(k);
    if (at == std::string::npos) return "";
    at = json.find('"', json.find(':', at + k.size()));
    if (at == std::string::npos) return "";
    size_t end = at + 1;
    while (end < json.size() && json[end] != '"') end += json[end] == '\\' ? 2 : 1;
    return json.substr(at + 1, end - at - 1);
}

// A field of an inline table ("place = { tab = \"graphics\", order = 30 }"): its value as written, quotes dropped
inline std::string toml_inline(const std::string& value, const std::string& key) {
    size_t at = value.find(" " + key + " = ");
    if (at == std::string::npos) at = value.find("{" + key + " = ");
    if (at == std::string::npos) return "";
    at += key.size() + 4;
    size_t end = value.find_first_of(",}", at);
    std::string v = value.substr(at, end - at);
    while (!v.empty() && v.back() == ' ') v.pop_back();
    if (v.size() >= 2 && v.front() == '"') v = v.substr(1, v.size() - 2);
    return v;
}
