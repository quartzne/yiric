#pragma once
#include "yiri/ast.hpp"
#include <string>
#include <utility>
#include <vector>

namespace yiri {
struct CompileOut {
  bool ok = false;
  Diagnostics diags;
  std::string cpp;
  bool host = false;
};

struct ImportedModule {
  std::string name;
  std::string text;
  ParseOut parsed;
};

CompileOut compile_host(File main, std::vector<ImportedModule> imports);
std::string render_diags(const std::string& path, const std::string& src, const Diagnostics& d);
std::vector<ImportedModule> load_imports(const File& file, const std::string& dir, Diagnostics& diags);

}
