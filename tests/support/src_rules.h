// Text rules a wiring.toml cannot say (a function's scope, an order): each needle in a piece of source, in order or not.
#pragma once
#include "source_text.h"

#include <initializer_list>
#include <string>

inline void src_has_all(const std::string& text, std::initializer_list<const char*> needles) {
    for (const char* n : needles) CHECK_MESSAGE(src_has(text, n), "not in the source: ", n);
}

inline void src_lacks(const std::string& text, std::initializer_list<const char*> needles) {
    for (const char* n : needles) CHECK_MESSAGE(!src_has(text, n), "in the source: ", n);
}

// Each needle after the one before it.
inline void src_in_order(const std::string& text, std::initializer_list<const char*> needles) {
    size_t at = 0;
    for (const char* n : needles) {
        const size_t next = text.find(n, at);
        CHECK_MESSAGE(next != std::string::npos, "not in the source in this order: ", n);
        if (next == std::string::npos) return;
        at = next + 1;
    }
}

// The function (or block) of a repo file from its marker, as cuts.toml's block.
inline std::string repo_block(const std::string& file, const std::string& marker) {
    return src_block(read_repo_file(file), marker);
}
