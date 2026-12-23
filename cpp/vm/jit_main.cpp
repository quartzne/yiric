#include "yiri/compile.hpp"
#include "yiri/vm.hpp"
#include "yiri_host_rt.hpp"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

struct Args {
  std::string input;
  std::vector<std::string> rest;
  bool version = false;
  bool help = false;
};

void usage() {
  std::cerr << "yiri_jit: host-profile interpreter (experimental)\n"
            << "usage: yiri_jit <input.yiri> [args...]\n"
            << "       yiri_jit --version | --help\n";
}

}

namespace {
using Clock = std::chrono::steady_clock;
Clock::time_point g_t0;
const bool g_phases = std::getenv("YIRI_JIT_PHASES") != nullptr;
void phase(const char* what) {
  if (!g_phases) return;
  const auto now = Clock::now();
  std::cerr << "[phase] " << what << " "
            << std::chrono::duration_cast<std::chrono::microseconds>(now - g_t0).count() / 1000.0
            << " ms\n";
  g_t0 = now;
}
}

int main(int argc, char** argv) {
  g_t0 = Clock::now();
  Args a;
  for (int i = 1; i < argc; i++) {
    std::string s = argv[i];
    if (a.input.empty()) {
      if (s == "-h" || s == "--help") { a.help = true; continue; }
      if (s == "-V" || s == "--version") { a.version = true; continue; }
      a.input = s;
      continue;
    }
    a.rest.push_back(s);
  }
  if (a.version) {
    std::cout << "yiri_jit 0.4-vm (experimental, host profile)\n";
    return 0;
  }
  if (a.help || a.input.empty()) {
    usage();
    return a.help ? 0 : 2;
  }

  std::string src;
  try {
    src = yiri::read_file(a.input);
  } catch (...) {
    std::cerr << "yiri_jit: cannot read " << a.input << "\n";
    return 1;
  }

  auto parsed = yiri::parse_source(src);
  if (parsed.diags.has_errors()) {
    std::cerr << yiri::render_diags(a.input, src, parsed.diags);
    return 1;
  }
  if (!yiri::looks_host(parsed.file)) {
    std::cerr << "yiri_jit: host-profile module or @host entry expected (got kernel unit)\n";
    return 2;
  }

  std::filesystem::path dir = std::filesystem::path(a.input).parent_path();
  if (dir.empty()) dir = ".";
  yiri::Diagnostics extra;
  auto imports = yiri::load_imports(parsed.file, dir.string(), extra);
  if (extra.has_errors()) {
    std::cerr << yiri::render_diags(a.input, src, extra);
    return 1;
  }

  std::vector<std::string> texts;
  std::vector<yiri::File> files;
  std::vector<yiri::Diagnostics> diags;
  for (auto& [name, text] : imports) {
    texts.push_back(text);
    (void)name;
    auto p = yiri::parse_source(text);
    if (p.diags.has_errors()) {
      std::cerr << yiri::render_diags(name, text, p.diags);
      return 1;
    }
    files.push_back(std::move(p.file));
  }
  files.push_back(std::move(parsed.file));

  yiri::vm::Program prog;
  for (auto& f : files) {
    for (auto& it : f.items) {
      switch (it.kind) {
        case yiri::ItemKind::Function:
          prog.fns[it.fn.name] = &it.fn;
          break;
        case yiri::ItemKind::Struct:
          prog.structs[it.strukt.name] = &it.strukt;
          break;
        case yiri::ItemKind::Enum:
          for (size_t n = 0; n < it.en.tags.size(); n++)
            prog.enum_tags[it.en.name + "::" + it.en.tags[n]] = (int64_t)n;
          break;
        case yiri::ItemKind::Const:
          if (it.cst.value) prog.item_consts[it.cst.name] = &it;
          break;
        default:
          break;
      }
    }
  }

  std::vector<std::string> run_argv;
  run_argv.push_back(a.input);
  for (auto& r : a.rest) run_argv.push_back(r);

  phase("parse+link");
  std::string err;
  int rc = yiri::vm::run_host(prog, "main", run_argv, err);
  phase("run");
  if (rc == -1) {
    std::cerr << "yiri_jit: " << err << "\n";
    return 70;
  }
  return rc;
}
