// vk_draw.cpp's namespace-scope thread_locals have no constructor or destructor (a standard container, or a struct of
// the file holding one): with llvm-mingw every use of one calls the file's TLS init (~2.4% of the replay thread).
#include "check.h"
#include "std_all.h"
#include <regex>
#include <sstream>

TEST_CASE("namespace-scope thread_locals are light; the heavy ones are TLS_OBJECTs") {
  const std::string text = read_repo_file("gpu/vk/vk_draw.cpp");
  const std::regex heavy_type("std::(vector|unordered_map|map|unordered_set|set|string|deque|list|unique_ptr|shared_ptr|function|array)\\b");
  std::map<std::string, std::string> bodies;   // (the structs defined at a line's start)
  const std::regex struct_start("(^|\\n)struct (\\w+)\\s*\\{");
  for (auto it = std::sregex_iterator(text.begin(), text.end(), struct_start); it != std::sregex_iterator(); ++it) {
    size_t i = it->position() + it->length();
    const size_t from = i;
    for (int depth = 1; depth && i < text.size(); i++) depth += (text[i] == '{') - (text[i] == '}');
    bodies[(*it)[2]] = text.substr(from, i - from);
  }
  std::set<std::string> heavy;
  for (bool more = true; more;) {
    more = false;
    for (const auto& [name, body] : bodies) {
      if (heavy.count(name)) continue;
      bool h = std::regex_search(body, heavy_type);
      for (const auto& x : heavy) h = h || std::regex_search(body, std::regex("\\b" + x + "\\b"));
      if (h) heavy.insert(name), more = true;
    }
  }
  const std::regex decl("^(?:static\\s+)?thread_local\\s+(?:const\\s+)?([\\w:<>,\\s*]+?)\\s*\\b(\\w+)\\s*(?:\\[[^\\]]*\\]\\s*)*(?:=|;|\\{)");
  std::istringstream lines(text);
  int n = 0, objects = 0;
  for (std::string line; std::getline(lines, line);) {
    n++;
    objects += line.rfind("TLS_OBJECT(", 0) == 0;
    std::smatch m;
    if (!std::regex_search(line, m, decl)) continue;
    std::string type = m[1];
    while (!type.empty() && type.back() == ' ') type.pop_back();
    if (!type.empty() && type.back() == '*') continue;
    const std::string base = type.substr(0, type.find('<'));
    CHECK_MESSAGE(!(std::regex_search(type, heavy_type) || heavy.count(base)), "line ", n, ": ", m[2].str(), " (", type, "): use TLS_OBJECT");
  }
  CHECK(objects >= 10);   // (else this looks in the wrong place)
}
