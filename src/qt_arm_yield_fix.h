// Workaround for Homebrew Qt with newer Apple clang (Command Line Tools for
// the macOS 26.5+/27 SDK): QtCore/qyieldcpu.h calls __yield() on arm64, but
// the compiler no longer declares it implicitly.  arm_acle.h provides it.
// Force-included for every C++ file via QMAKE_CXXFLAGS in Hornet.pro.
#pragma once
#if defined(__aarch64__) || defined(__arm__)
#include <arm_acle.h>
#endif
