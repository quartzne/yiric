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

CompileOut compile_host(const std::string& src, const std::string& path,
                        const std::vector<std::pair<std::string, std::string>>& extras);
std::string render_diags(const std::string& path, const std::string& src, const Diagnostics& d);
std::vector<std::pair<std::string, std::string>> load_imports(
    const File& file, const std::string& dir, Diagnostics& diags);

}
