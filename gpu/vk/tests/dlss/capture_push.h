// For the motion capture's checks (#1449): the declarations of a block of source text, to compare a shader's push
// constants with the C++ struct the chain pushes.
#pragma once
#include "source_text.h"
#include <string>
#include <vector>

// The declarations of a block, comments off: "uint a;  // x\n vec2 b;" -> {"uint a", "vec2 b"}
inline std::vector<std::string> declarations(const std::string& text, const std::string& start, const std::string& end) {
    const size_t from = src_at(text, start);
    if (from == std::string::npos) return {};
    std::string body = text.substr(from + start.size());
    body = body.substr(0, body.find(end));
    std::vector<std::string> out;
    std::string decl;
    for (size_t i = 0; i <= body.size(); i++) {
        if (i + 1 < body.size() && body[i] == '/' && body[i + 1] == '/') {
            i = body.find('\n', i);
            if (i == std::string::npos) break;
        }
        if (i < body.size() && body[i] != ';') {
            decl += body[i];
            continue;
        }
        const size_t a = decl.find_first_not_of(" \t\r\n"), b = decl.find_last_not_of(" \t\r\n");
        if (a != std::string::npos) out.push_back(decl.substr(a, b + 1 - a));
        decl.clear();
    }
    return out;
}
