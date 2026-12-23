#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

int main(int argc, char** argv) {
  std::string entry, bin;
  for (int i = 2; i + 1 < argc; i++) {
    if (std::string(argv[i]) == "-E") entry = argv[i + 1];
    if (std::string(argv[i]) == "-Fo") bin = argv[i + 1];
  }
  std::ostringstream text;
  if (argc > 1) text << std::ifstream(argv[1]).rdbuf();
  if (entry.rfind("slow", 0) == 0) std::this_thread::sleep_for(std::chrono::milliseconds(300));
  std::cout << "fake dxc: compiled " << entry << "\n";
  if (text.str().find("void " + entry + "(") == std::string::npos) {
    std::cerr << "fake dxc: no entry " << entry << " in " << (argc > 1 ? argv[1] : "") << "\n";
    return 1;
  }
  std::cerr << "fake dxc: a warning in " << entry << "\n";
  if (entry.rfind("bad", 0) == 0) return 1;
  if (entry.rfind("mute", 0) == 0) return 0;
  std::ofstream(bin, std::ios::binary) << entry;
  return 0;
}
