cmake_minimum_required(VERSION 3.10)
project(vuprs VERSION 1.0.0)

# Lowest version the installed release allows downgrading to. Written into
# vuprs/version.json and checked by the updater.
set(VUPRS_MIN_VERSION "1.0.0")

# Set C++ standard

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -lm")
find_package(Threads REQUIRED)

if(CMAKE_CROSSCOMPILING)
    add_compile_options(-O3 -march=armv8-a)
else()
    add_compile_options(-O3 -march=native)
endif()

add_subdirectory(3rdparty/eigen)
add_subdirectory(3rdparty/fftw3)
add_subdirectory(tools/fpga-cli)

# Small host/board helper used by the shell updater for JSON/SHA-256/config
# verification and update state writing.
add_executable(vuprs_update_tool
    tools/update-tool/main.cpp
    server/update/sha256.cpp)
set_target_properties(vuprs_update_tool PROPERTIES OUTPUT_NAME "vuprs-update-tool")
target_include_directories(vuprs_update_tool PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty
    ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/nlohmann)
target_compile_features(vuprs_update_tool PRIVATE cxx_std_17)
if(NOT MSVC)
    target_compile_options(vuprs_update_tool PRIVATE -Wall -Wextra)
endif()

set(VUPRS_THIRD_PARTY_INCLUDES
    ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty
    ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/nlohmann
    ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/eigen
    ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/fftw3
    ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/fftw3/api
    ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/rknpu2/librknn_api/include
)

# Core library: FPGA access, DSP/beamforming, hybrid scheduler and infrastructure.
file(GLOB_RECURSE FPGA_SRC "${CMAKE_CURRENT_SOURCE_DIR}/core/fpga/*.cpp")
file(GLOB_RECURSE MISC_SRC "${CMAKE_CURRENT_SOURCE_DIR}/core/misc/*.cpp")
file(GLOB_RECURSE LOGGER_SRC "${CMAKE_CURRENT_SOURCE_DIR}/core/logger/*.cpp")
file(GLOB_RECURSE ALGORITHM_SRC "${CMAKE_CURRENT_SOURCE_DIR}/core/algo/*.cpp")
file(GLOB_RECURSE HYBRID_BF_SRC "${CMAKE_CURRENT_SOURCE_DIR}/core/hybrid/*.cpp")

add_library(vuprs_core STATIC
    ${FPGA_SRC}
    ${MISC_SRC}
    ${LOGGER_SRC}
    ${ALGORITHM_SRC}
    ${HYBRID_BF_SRC})
target_include_directories(vuprs_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/core
    ${VUPRS_THIRD_PARTY_INCLUDES})
target_link_directories(vuprs_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/rknpu2/librknn_api/aarch64)
target_link_libraries(vuprs_core PUBLIC Threads::Threads m fftw3 rknnrt)
if(NOT MSVC)
    target_compile_options(vuprs_core PRIVATE -Wall -Wextra)
endif()

# Standalone Asio-based network layer (host-buildable: no FPGA/RKNN dependency).
file(GLOB_RECURSE NET_SRC "${CMAKE_CURRENT_SOURCE_DIR}/server/net/*.cpp")
add_library(vuprs_net STATIC ${NET_SRC})
target_include_directories(vuprs_net PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/core
    ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty
    ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/asio/include)
target_compile_definitions(vuprs_net PUBLIC ASIO_STANDALONE)
target_compile_features(vuprs_net PUBLIC cxx_std_17)
target_link_libraries(vuprs_net PUBLIC Threads::Threads)
if(WIN32)
    target_link_libraries(vuprs_net PUBLIC ws2_32 mswsock)
endif()
if(NOT MSVC)
    target_compile_options(vuprs_net PRIVATE -Wall -Wextra)
endif()

option(VUPRS_BUILD_NET_TOOLS "Build the Asio mock server and network tests" ON)
if(VUPRS_BUILD_NET_TOOLS)
    add_executable(vuprs_mock_server server/test/mock_server.cpp)
    target_link_libraries(vuprs_mock_server PRIVATE vuprs_net)
    if(NOT MSVC)
        target_compile_options(vuprs_mock_server PRIVATE -Wall -Wextra)
    endif()

    enable_testing()
    add_executable(vuprs_net_tests server/test/net_tests.cpp)
    target_link_libraries(vuprs_net_tests PRIVATE vuprs_net)
    if(NOT MSVC)
        target_compile_options(vuprs_net_tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME vuprs_net_tests COMMAND vuprs_net_tests)
endif()

file(GLOB_RECURSE SERVER_SRC "${CMAKE_CURRENT_SOURCE_DIR}/server/*.cpp")
list(FILTER SERVER_SRC EXCLUDE REGEX "/net/")
list(FILTER SERVER_SRC EXCLUDE REGEX "/test/")

add_executable(server main.cpp ${SERVER_SRC})
target_link_libraries(server PRIVATE vuprs_core vuprs_net)
if(NOT MSVC)
    target_compile_options(server PRIVATE -Wall -Wextra)
endif()
