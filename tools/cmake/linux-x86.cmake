# CMake toolchain: 32-bit x86 Linux, using the compiler unpacked by tools/scripts/setup_x86.sh.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR i686)
get_filename_component(_deps "${CMAKE_CURRENT_LIST_DIR}/../../.deps" ABSOLUTE)
if(NOT EXISTS "${_deps}/x86/.provisioned" OR NOT EXISTS "${_deps}/ssl-linux-x86/lib/libssl.a")
    message(FATAL_ERROR "32-bit toolchain or OpenSSL missing — run tools/scripts/setup_x86_openssl.sh")
endif()
set(CMAKE_C_COMPILER "${_deps}/x86/bin/x86-linux-gcc")
set(CMAKE_CXX_COMPILER "${_deps}/x86/bin/x86-linux-g++")
set(OPENSSL_ROOT_DIR "${_deps}/ssl-linux-x86")
set(OPENSSL_USE_STATIC_LIBS ON)
# The 32-bit sanitizer runtimes are unpacked, not installed, so the loader needs their location.
set(CMAKE_BUILD_RPATH "${_deps}/x86/root/usr/lib32")
