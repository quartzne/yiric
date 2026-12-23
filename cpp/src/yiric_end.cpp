#include <cstdio>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <string>

namespace {
struct Ending {
  std::ios_base::Init streams;
  bool has_out = true;

  Ending() {
#ifdef _WIN32
    has_out = _fileno(stdout) >= 0;
#endif
    std::set_terminate([] {
      const char* why = "an unknown error";
      std::string text;
      if (const auto e = std::current_exception()) {
        try {
          std::rethrow_exception(e);
        } catch (const std::exception& x) {
          text = x.what();
          why = text.c_str();
        } catch (...) {
        }
      }
      std::cerr << "yiric: ended by an error: " << why << "\n";
      std::_Exit(1);
    });
  }

  ~Ending() {
    std::cout.flush();
    if (std::cout || !has_out) return;
    std::cerr << "yiric: cannot write to the standard output\n";
    std::_Exit(1);
  }
} ending;

}
