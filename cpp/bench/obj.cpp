#include "yiri/bench.hpp"

#include <fstream>
#include <iostream>
#include <sstream>

namespace yiri::bench {
namespace {
struct Lenient {
  static constexpr std::size_t kShown = 5;
  std::size_t count = 0;

  void note(const std::filesystem::path& path, std::size_t line_no, const std::string& what) {
    if (++count <= kShown) {
      std::cerr << path.string() << ":" << line_no << ": warning: " << what << "\n";
    }
  }
  void summary(const std::filesystem::path& path) const {
    if (count > kShown) {
      std::cerr << path.string() << ": warning: " << (count - kShown) << " more lines read leniently\n";
    }
  }
};

float parse_f(const std::string& tok, const std::filesystem::path& path, std::size_t line_no,
              Lenient& lenient) {
  float v = 0.0f;
  std::size_t used = 0;
  try {
    v = std::stof(tok, &used);
  } catch (...) {
    throw std::runtime_error(path.string() + ":" + std::to_string(line_no) + ": bad float `" + tok +
                             "`");
  }
  if (used != tok.size()) {
    lenient.note(path, line_no,
                 "number `" + tok + "` has trailing text, read as " + std::to_string(v));
  }
  return v;
}

}

Scene load_obj(const std::filesystem::path& path) {
  std::ifstream in(path);
  if (!in) throw std::runtime_error("cannot open " + path.string());

  Scene s;
  Lenient lenient;
  std::string line;
  std::size_t line_no = 0;
  while (std::getline(in, line)) {
    ++line_no;
    auto first = line.find_first_not_of(" \t\r");
    if (first == std::string::npos) continue;
    line = line.substr(first);
    if (line.empty() || line[0] == '#') continue;

    std::istringstream iss(line);
    std::string tag;
    iss >> tag;
    if (tag == "v") {
      std::string xs, ys, zs;
      if (!(iss >> xs >> ys >> zs)) {
        throw std::runtime_error(path.string() + ":" + std::to_string(line_no) +
                                 ": missing vertex component");
      }
      s.vertices.push_back({parse_f(xs, path, line_no, lenient), parse_f(ys, path, line_no, lenient),
                            parse_f(zs, path, line_no, lenient)});
    } else if (tag == "f") {
      std::vector<std::uint32_t> face;
      std::string tok;
      while (iss >> tok) {
        const auto slash = tok.find('/');
        const std::string first_idx = slash == std::string::npos ? tok : tok.substr(0, slash);
        if (first_idx.empty()) {
          lenient.note(path, line_no, "face token `" + tok + "` has no vertex index, skipped");
          continue;
        }
        int raw = 0;
        std::size_t used = 0;
        try {
          raw = std::stoi(first_idx, &used);
        } catch (...) {
          throw std::runtime_error(path.string() + ":" + std::to_string(line_no) +
                                   ": bad face index `" + tok + "`");
        }
        if (used != first_idx.size()) {
          lenient.note(path, line_no,
                       "face index `" + first_idx + "` has trailing text, read as " +
                           std::to_string(raw));
        }
        std::uint32_t idx = 0;
        if (raw < 0) {
          idx = static_cast<std::uint32_t>(static_cast<int>(s.vertices.size()) + raw);
        } else {
          idx = static_cast<std::uint32_t>(raw - 1);
        }
        if (idx >= s.vertices.size()) {
          throw std::runtime_error(path.string() + ":" + std::to_string(line_no) + ": vertex " +
                                   std::to_string(raw) + " out of range");
        }
        face.push_back(idx);
      }
      if (face.size() < 3) continue;
      for (std::size_t i = 1; i + 1 < face.size(); ++i) {
        s.indices.insert(s.indices.end(), {face[0], face[i], face[i + 1]});
      }
    }
  }

  if (s.vertices.empty() || s.indices.size() < 3) {
    throw std::runtime_error(path.string() + " has no triangles");
  }
  lenient.summary(path);
  return s;
}

}
