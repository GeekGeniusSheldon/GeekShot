// The mesh fallback checks' reading of a function's text: from its signature to the "}" that closes it at a line's start.
#pragma once
#include "source_text.h"
#include <string>
inline std::string fn_text(const std::string& src, const std::string& signature) {
    const size_t at = src_at(src, signature);
    if (at == std::string::npos) return "";
    return src.substr(at, src.find("\n}\n", at) - at);
}
