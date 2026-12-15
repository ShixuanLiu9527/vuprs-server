# rk3568_toolchain.cmake
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64) # Set to ARM64
# Set C/C++ Cross-Compiler absolute path here.
# The release workflow overrides these paths with BEAMEDGE_C_COMPILER and
# BEAMEDGE_CXX_COMPILER; local builds keep the defaults below.
set(BEAMEDGE_DEFAULT_C_COMPILER "/usr/local/arm/gcc-linaro-7.5.0-2019.12-x86_64_aarch64-linux-gnu/bin/aarch64-linux-gnu-gcc")
set(BEAMEDGE_DEFAULT_CXX_COMPILER "/usr/local/arm/gcc-linaro-7.5.0-2019.12-x86_64_aarch64-linux-gnu/bin/aarch64-linux-gnu-g++")

if(DEFINED ENV{BEAMEDGE_C_COMPILER} AND NOT "$ENV{BEAMEDGE_C_COMPILER}" STREQUAL "")
    set(CMAKE_C_COMPILER "$ENV{BEAMEDGE_C_COMPILER}")
else()
    set(CMAKE_C_COMPILER "${BEAMEDGE_DEFAULT_C_COMPILER}")
endif()

if(DEFINED ENV{BEAMEDGE_CXX_COMPILER} AND NOT "$ENV{BEAMEDGE_CXX_COMPILER}" STREQUAL "")
    set(CMAKE_CXX_COMPILER "$ENV{BEAMEDGE_CXX_COMPILER}")
else()
    set(CMAKE_CXX_COMPILER "${BEAMEDGE_DEFAULT_CXX_COMPILER}")
endif()
# Search rules
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
