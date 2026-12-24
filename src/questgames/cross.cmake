# To build the engine on an x86_64 PC: clang with an arm64 multiarch system (Debian, Ubuntu) as the sysroot.
# SPDX-License-Identifier: GPL-3.0-or-later
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(triple aarch64-linux-gnu)
foreach(lang C CXX ASM)
  set(CMAKE_${lang}_COMPILER_TARGET ${triple})
endforeach()
if(NOT CMAKE_C_COMPILER)
  set(CMAKE_C_COMPILER clang)
  set(CMAKE_CXX_COMPILER clang++)
endif()
set(CMAKE_CXX_FLAGS_INIT "-stdlib=libc++")
# the C++ library inside the program, and out of sight of the drivers and of the JVM, which bring their own
set(CMAKE_EXE_LINKER_FLAGS_INIT "-stdlib=libc++ -static-libstdc++ -static-libgcc -fuse-ld=lld -Wl,--exclude-libs,ALL -Wl,--as-needed")
set(CMAKE_LIBRARY_ARCHITECTURE ${triple})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
# the arm64 libraries' own .pc files: without this SDL finds neither PipeWire nor PulseAudio, says nothing, and plays through ALSA
set(ENV{PKG_CONFIG_LIBDIR} "/usr/lib/${triple}/pkgconfig:/usr/share/pkgconfig")
set(OPENSSL_USE_STATIC_LIBS TRUE)
