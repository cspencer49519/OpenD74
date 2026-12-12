#!/bin/sh
# Build the TI C6000 (C674x DSP) cross toolchain used for the TH-D74 DSP patches:
#   binutils 2.47 (tic6x-elf) + GCC 15.3 (C only, freestanding, libgcc)
# into ./toolchain. Tested on macOS (Apple Silicon) with Homebrew; reported to build on Ubuntu under Windows WSL.
#
#   macOS:          brew install gmp mpfr libmpc isl
#   Ubuntu / WSL:   sudo apt install build-essential curl xz-utils libgmp-dev libmpfr-dev libmpc-dev libisl-dev zlib1g-dev
#
# Notes that cost time to discover:
#  - GCC's bundled zlib 1.1.4 does not compile against the macOS 27 SDK -> --with-system-zlib
#  - use Apple clang (/usr/bin/clang); Homebrew LLVM in CC/CXX also hit the zlib issue
#  - Linux: the host gcc/g++ and the distribution's gmp/mpfr/mpc/isl/zlib dev packages work as is
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
PREFIX="$ROOT/toolchain"
SRC="$PREFIX/src"
BINUTILS=2.47
GCC=15.3.0
mkdir -p "$SRC"
cd "$SRC"
[ -f binutils-$BINUTILS.tar.xz ] || curl -sSLO https://ftp.gnu.org/gnu/binutils/binutils-$BINUTILS.tar.xz
[ -f gcc-$GCC.tar.xz ] || curl -sSLO https://ftp.gnu.org/gnu/gcc/gcc-$GCC/gcc-$GCC.tar.xz
[ -d binutils-$BINUTILS ] || tar xf binutils-$BINUTILS.tar.xz
[ -d gcc-$GCC ] || tar xf gcc-$GCC.tar.xz

JOBS=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
if [ "$(uname -s)" = Darwin ]; then
  export PATH="$PREFIX/bin:/usr/bin:$PATH" CC=/usr/bin/clang CXX=/usr/bin/clang++
  GCC_LIBS="--with-gmp=$(brew --prefix gmp) --with-mpfr=$(brew --prefix mpfr) --with-mpc=$(brew --prefix libmpc) --with-isl=$(brew --prefix isl)"
else
  export PATH="$PREFIX/bin:$PATH" CC="${CC:-gcc}" CXX="${CXX:-g++}"
  GCC_LIBS=""
fi

mkdir -p build-binutils && cd build-binutils
../binutils-$BINUTILS/configure --target=tic6x-elf --prefix="$PREFIX" --disable-nls --disable-werror --disable-gdb --disable-sim
make -j"$JOBS" && make install
cd ..

mkdir -p build-gcc && cd build-gcc
../gcc-$GCC/configure --target=tic6x-elf --prefix="$PREFIX" --enable-languages=c \
  --without-headers --with-newlib --with-system-zlib --disable-shared --disable-threads --disable-nls \
  --disable-libssp --disable-libquadmath --disable-libgomp --disable-multilib $GCC_LIBS
make -j"$JOBS" all-gcc all-target-libgcc
make install-gcc install-target-libgcc
echo "toolchain installed in $PREFIX/bin"
