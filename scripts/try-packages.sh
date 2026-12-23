#!/bin/sh
set -eu

if [ $# -ne 2 ]; then
  echo "usage: scripts/try-packages.sh <folder with the packages> <new folder to work in>" >&2
  exit 2
fi
source=$(cd "$(dirname "$0")/.." && pwd)
packages=$(cd "$1" && pwd)
version=$(head -n 1 "$source/VERSION")
mkdir "$2"
work=$(cd "$2" && pwd)
yiri_home=${YIRI_HOME:-$HOME/.yiri}

fail() { echo "FAILED: $1" >&2; exit 1; }
ok() { echo "ok: $1"; }

test ! -e "$yiri_home" || fail "$yiri_home exists: yiri is installed here, and this script would remove it"

mkdir "$work/cli" "$work/library package"
tar -xzf "$packages/yiri-cli-$version-linux-x64.tar.gz" -C "$work/cli"
tar -xzf "$packages/yiri-lib-$version-linux-x64.tar.gz" -C "$work/library package"
cli="$work/cli/yiri-cli-$version-linux-x64"
library="$work/library package/yiri-lib-$version-linux-x64"
documents="$library/share/doc/yiri"
for name in yiric yiri LICENSE NOTICE.md README.md; do test -f "$cli/$name" || fail "$name is missing in $cli"; done

(cd "$cli" && ./yiri install) | tee "$work/install.txt"
line=$(sed -n 's/^ *\(\. ".*env"\)$/\1/p' "$work/install.txt")
test -n "$line" || fail "yiri install prints the line for the startup file"
printf '%s\n' "$line" > "$work/startup"
. "$work/startup"
test "$(command -v yiric)" = "$yiri_home/bin/yiric" || fail "a shell with the printed line finds the installed yiric"
yiric --version | grep -F "yiric $version (" || fail "yiric tells its version"
yiri --version | grep -F "yiri $version (" || fail "yiri tells its version"
ok "the archive of the command line installs"

mkdir "$work/compiled"
yiric "$documents/examples/wavefront-sort.yiri" -o "$work/compiled/wf"
test "$(ls "$work/compiled" | grep -c '\.spv$')" -eq 9 || fail "yiric compiles an example"
ok "yiric compiles an example of the library package"

cmake -S "$documents/samples/host-plan" -B "$work/host-plan" -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$library"
cmake --build "$work/host-plan"
"$work/host-plan/yiri_host_plan" "$documents/samples/host-plan/fixture.yiri.json" 64 | grep -F "sequence trace_visibility"
ok "samples/host-plan runs, built against the library package"

cmake -S "$documents/samples/render" -B "$work/render" -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$library"
grep "^YIRIC_EXE:[A-Z]*=$yiri_home/bin/yiric\$" "$work/render/CMakeCache.txt" || fail "samples/render uses the installed yiric"
cmake --build "$work/render" --parallel 4
"$work/render/yiri_render" --help > "$work/render-help.txt"
ok "samples/render builds and starts"

mkdir "$work/shared"
cat > "$work/shared/CMakeLists.txt" <<'END'
cmake_minimum_required(VERSION 3.20)
project(shared_library LANGUAGES CXX)
find_package(yiri 1.0 CONFIG REQUIRED COMPONENTS manifest runtime_vk)
add_library(engine_plugin SHARED plugin.cpp)
target_compile_features(engine_plugin PRIVATE cxx_std_20)
target_link_libraries(engine_plugin PRIVATE yiri::runtime_vk)
target_link_options(engine_plugin PRIVATE
  "LINKER:--whole-archive,$<TARGET_FILE:yiri::runtime_vk>,$<TARGET_FILE:yiri::manifest>,--no-whole-archive" "LINKER:-z,text")
END
echo '#include <yiri/runtime_vk.hpp>' > "$work/shared/plugin.cpp"
cmake -S "$work/shared" -B "$work/shared/build" "-DCMAKE_PREFIX_PATH=$library"
cmake --build "$work/shared/build"
ok "the static libraries go into a shared library"

yiri uninstall
test ! -e "$yiri_home" || fail "$yiri_home is still there"
ok "yiri uninstall leaves nothing"
echo "all packages work"
