// Reading a source's text for the checks that pin an order or a count a wiring.toml rule cannot say (tests/README.md):
// src_block (cuts.py's block, simplified: from the marker to the brace closing the first { after it), src_at (where a
// needle is, a failed CHECK when it is missing) and src_count.
#pragma once
#include "check.h"

#include <string>

// From marker to the } closing the first { after it ("" and a failed CHECK when the marker is missing).
inline std::string src_block(const std::string& text, const std::string& marker) {
  const size_t start = text.find(marker);
  CHECK_MESSAGE(start != std::string::npos, "not in the source: ", marker);
  if (start == std::string::npos) return "";
  size_t i = text.find('{', start);
  if (i == std::string::npos) return "";
  int depth = 0;
  for (; i < text.size(); i++) {
    const char c = text[i];
    if (c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
      i = text.find('\n', i);
      if (i == std::string::npos) break;
      continue;
    }
    if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
      i = text.find("*/", i + 2);
      if (i == std::string::npos) break;
      i++;
      continue;
    }
    if (c == '"' || c == '\'') {
      for (i++; i < text.size() && text[i] != c && text[i] != '\n'; i++)
        if (text[i] == '\\') i++;
      continue;
    }
    if (c == '{') depth++;
    if (c == '}' && --depth == 0) return text.substr(start, i + 1 - start);
  }
  return text.substr(start);
}

// Where needle is in text, from `from` (npos, and a failed CHECK, when it is not).
inline size_t src_at(const std::string& text, const std::string& needle, size_t from = 0) {
  const size_t at = text.find(needle, from);
  CHECK_MESSAGE(at != std::string::npos, "not in the source: ", needle);
  return at;
}

inline bool src_has(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }

inline int src_count(const std::string& text, const std::string& needle) {
  int n = 0;
  for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) n++;
  return n;
}
