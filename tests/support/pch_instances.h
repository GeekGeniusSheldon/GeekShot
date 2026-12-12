// The last header of the precompiled headers (tests/CMakeLists.txt): it uses the standard library's templates the
// checks use most, std::regex above all, so that clang instantiates them once in the PCH (-fpch-instantiate-templates)
// and compiles them once into its object (-fpch-codegen), not again in every check. Defines nothing a check reads.
#pragma once
#include <chrono>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

inline void ls_pch_instances() {
  std::string s;
  std::smatch m;
  std::regex r("a"), r2("a", std::regex::ECMAScript | std::regex::multiline);
  (void)std::regex_search(s, m, r);
  (void)std::regex_search(s, r);
  (void)std::regex_search(s.cbegin(), s.cend(), m, r2);
  (void)std::regex_match(s, r);
  (void)std::regex_match(s, m, r);
  (void)std::regex_replace(s, r, "x");
  (void)std::regex_replace(s, r, std::string("x"));
  for (std::sregex_iterator i(s.begin(), s.end(), r), e; i != e; ++i) (void)(*i)[1].str();
  for (std::sregex_token_iterator i(s.begin(), s.end(), r, -1), e; i != e; ++i) (void)i->str();
  std::ostringstream o;
  o << s << 1 << 1.0;
  (void)o.str();
}

// <chrono> brings <format>, whose string sinks' virtual functions every check instantiated again at its end (their
// vtables are used by inline std::vformat): declared here, defined once in pch_instances.cpp, which every check that
// takes a precompiled header links. (libstdc++ 16's internals, the release it was measured on)
#if defined(_GLIBCXX_RELEASE) && _GLIBCXX_RELEASE >= 16 && __cplusplus >= 202002L && __has_include(<format>)
#define LS_PCH_FORMAT_SINKS 1
extern template class std::__format::_Seq_sink<std::string>;
extern template class std::__format::_Seq_sink<std::wstring>;
#endif
