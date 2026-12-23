#include "yiri/compile.hpp"
#include "yiri_host_rt.hpp"
#include <filesystem>
#include <sstream>
#include <unordered_set>

namespace yiri {
namespace {

std::pair<uint32_t, uint32_t> line_col(const std::string& src, uint32_t off) {
  uint32_t line = 1, col = 1;
  for (uint32_t i = 0; i < off && i < src.size(); i++) {
    if (src[i] == '\n') {
      line++;
      col = 1;
    } else {
      col++;
    }
  }
  return {line, col};
}

}

std::string render_diags(const std::string& path, const std::string& src, const Diagnostics& d) {
  std::ostringstream os;
  for (auto& item : d.items) {
    const char* sev = item.severity == Severity::Error ? "error" : "warning";
    if (item.span) {
      auto [ln, col] = line_col(src, item.span->start);
      os << path << ":" << ln << ":" << col << ": " << sev << ": " << item.message << "\n";
    } else {
      os << path << ": " << sev << ": " << item.message << "\n";
    }
    if (item.note) os << "  note: " << *item.note << "\n";
  }
  return os.str();
}

static std::filesystem::path module_path(const std::filesystem::path& dir, const std::string& name) {
  return dir / (name + ".yiri");
}

static void load_import_dfs(const std::string& name, const std::string& dir, Diagnostics& diags,
                            std::unordered_set<std::string>& seen,
                            std::vector<std::pair<std::string, std::string>>& extras) {
  if (seen.count(name)) return;
  seen.insert(name);
  auto p = module_path(dir, name);
  if (!std::filesystem::exists(p)) {
    diags.error("cannot import `" + name + "`: file not found", Span{});
    return;
  }
  auto text = read_file(p.string());
  auto parsed = parse_source(text);
  for (auto& im : parsed.file.imports) load_import_dfs(im, dir, diags, seen, extras);
  extras.push_back({name, text});
}

std::vector<std::pair<std::string, std::string>> load_imports(const File& file,
                                                             const std::string& dir,
                                                             Diagnostics& diags) {
  std::vector<std::pair<std::string, std::string>> extras;
  std::unordered_set<std::string> seen;
  for (auto& im : file.imports) load_import_dfs(im, dir, diags, seen, extras);
  return extras;
}

}
