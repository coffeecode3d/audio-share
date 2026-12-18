# Cross-compilation toolchain for 64-bit ARM Linux (aarch64).
#
# Install a cross toolchain first, e.g. on Debian/Ubuntu:
#   sudo apt install g++-aarch64-linux-gnu
# on Arch:
#   sudo pacman -S aarch64-linux-gnu-gcc
#
# Then:
#   cmake -S . -B build-aarch64 -DCMAKE_TOOLCHAIN_FILE=toolchain-aarch64.cmake
#   cmake --build build-aarch64
#
# No ARM ALSA development package is needed: libasound is loaded at runtime.

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
