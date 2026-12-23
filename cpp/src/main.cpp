#include "yiri/compile.hpp"
#include "yiri_host_rt.hpp"
#include <filesystem>
#include <iostream>
#include <string>

namespace {

struct Args {
  std::string input;
  std::string output;
  std::string target = "cpp";
  bool version = false;
};

void usage() {
  std::cerr << "yiric_seed: host-profile bootstrap only\n"
            << "usage: yiric_seed <input.yiri> --target cpp [-o out.cpp]\n";
}

Args parse_args(int argc, char** argv) {
  Args a;
  for (int i = 1; i < argc; i++) {
    std::string s = argv[i];
    if (s == "-h" || s == "--help") {
      usage();
      std::exit(0);
    }
    if (s == "--version" || s == "-V") {
      a.version = true;
      continue;
    }
    if ((s == "-o" || s == "--output") && i + 1 < argc) {
      a.output = argv[++i];
      continue;
    }
    if ((s == "-t" || s == "--target") && i + 1 < argc) {
      a.target = argv[++i];
      continue;
    }
    if (!s.empty() && s[0] == '-') {
      std::cerr << "yiric: unknown flag " << s << "\n";
      std::exit(2);
    }
    if (a.input.empty()) a.input = s;
    else {
      std::cerr << "yiric: unexpected argument " << s << "\n";
      std::exit(2);
    }
  }
  return a;
}

}

int main(int argc, char** argv) {
  auto args = parse_args(argc, argv);
  if (args.version) {
    std::cout << "yiric_seed 0.4-host-bootstrap\n";
    return 0;
  }
  if (args.input.empty()) {
    usage();
    return 2;
  }
  if (args.target != "cpp") {
    std::cerr << "yiric_seed: host bootstrap only; use self-host yiric for --target "
              << args.target << "\n";
    return 2;
  }

  std::string path = args.input;
  std::string src;
  try {
    src = yiri::read_file(path);
  } catch (...) {
    std::cerr << "yiric: cannot read " << path << "\n";
    return 1;
  }

  auto parsed = yiri::parse_source(src);
  if (parsed.diags.has_errors()) {
    std::cerr << yiri::render_diags(path, src, parsed.diags);
    return 1;
  }
  if (!yiri::looks_host(parsed.file)) {
    std::cerr << "yiric_seed: host-profile bootstrap only; kernel files are not compiled by the seed\n";
    return 2;
  }

  std::filesystem::path dir = std::filesystem::path(path).parent_path();
  if (dir.empty()) dir = ".";
  yiri::Diagnostics extra;
  auto imports = yiri::load_imports(parsed.file, dir.string(), extra);
  if (extra.has_errors()) {
    std::cerr << yiri::render_diags(path, src, extra);
    return 1;
  }
  for (auto& [name, text] : imports) {
    auto p = yiri::parse_source(text);
    if (p.diags.has_errors()) {
      std::cerr << yiri::render_diags((dir / (name + ".yiri")).string(), text, p.diags);
      return 1;
    }
  }
  auto out = yiri::compile_host(src, path, imports);
  if (!out.ok || out.diags.has_errors()) {
    std::cerr << yiri::render_diags(path, src, out.diags);
    return 1;
  }

  std::filesystem::path cpp_path = args.output.empty()
                                       ? std::filesystem::path(path).replace_extension(".cpp")
                                       : std::filesystem::path(args.output);
  if (cpp_path.extension() != ".cpp") cpp_path += ".cpp";
  yiri::write_file(cpp_path.string(), out.cpp);
  std::cerr << "yiric: wrote " << cpp_path.string() << "\n";
  return 0;
}
