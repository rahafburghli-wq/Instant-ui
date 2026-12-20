# Host (Linux x86_64) benchmarks for the Sodium+ Android GL hook detours.
#
# The mod itself only builds with the Android NDK. These benchmarks compile the
# unchanged mod sources against small stand-ins for the EGL/GLES and LeviLauncher
# preloader headers (host_stubs/), and replace the GL driver with a fake one, so
# the cost of the detours can be tracked with CodSpeed.
#
#   cmake -S native-mods/bedrock-sodium/benchmarks -B build/bench -DCODSPEED_MODE=simulation
#   cmake --build build/bench --parallel
#   codspeed run -m simulation -- ./build/bench/bench_gl_hooks
cmake_minimum_required(VERSION 3.22)
project(bedrock_sodium_benchmarks LANGUAGES CXX)

find_package(Threads REQUIRED)

include(FetchContent)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Release optimizations with debug symbols, so CodSpeed flame graphs show names.
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

set(BENCHMARK_DOWNLOAD_DEPENDENCIES ON)
set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    google_benchmark
    GIT_REPOSITORY https://github.com/CodSpeedHQ/codspeed-cpp
    GIT_TAG v3.0.1
    SOURCE_SUBDIR google_benchmark
)
FetchContent_MakeAvailable(google_benchmark)

set(SODIUM_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../src")

add_executable(bench_gl_hooks
    bench_gl_hooks.cpp
    "${SODIUM_SRC}/mod/BedrockSodium.cpp"
    "${SODIUM_SRC}/optimizer/DeviceProfile.cpp"
    native_render_stubs.cpp
)
target_include_directories(bench_gl_hooks PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/host_stubs"
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${SODIUM_SRC}"
)
target_link_libraries(bench_gl_hooks PRIVATE benchmark::benchmark Threads::Threads ${CMAKE_DL_LIBS})
