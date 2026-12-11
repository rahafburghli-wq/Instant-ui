cmake_minimum_required(VERSION 3.22)
project(sodium_plus_windows VERSION 2.1.0 LANGUAGES C CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Sodium+ Windows targets Windows x64 only.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
FetchContent_Declare(
    minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG v1.3.4
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(minhook)

add_library(sodium_plus_windows SHARED
    src/SodiumPlusWindows.cpp
)

target_compile_definitions(sodium_plus_windows PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
    SODIUM_PLUS_VERSION="2.1.0"
)
target_compile_options(sodium_plus_windows PRIVATE /W4 /permissive- /EHsc /utf-8)
target_link_libraries(sodium_plus_windows PRIVATE minhook d3d12 dxgi user32 gdi32)

set_target_properties(sodium_plus_windows PROPERTIES
    OUTPUT_NAME "sodium-plus"
    PREFIX ""
)

set(PACKAGE_DIR "${CMAKE_CURRENT_BINARY_DIR}/package")
set(PACKAGE_FILE "${CMAKE_CURRENT_BINARY_DIR}/sodium-plus-${PROJECT_VERSION}-windows-x64.mcmod")

add_custom_target(mcmod_package
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${PACKAGE_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${PACKAGE_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:sodium_plus_windows>" "${PACKAGE_DIR}/sodium-plus.dll"
    COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json" "${PACKAGE_DIR}/manifest.json"
    COMMAND "${CMAKE_COMMAND}" -E chdir "${PACKAGE_DIR}" "${CMAKE_COMMAND}" -E tar "cf" "${PACKAGE_FILE}" --format=zip "manifest.json" "sodium-plus.dll"
    DEPENDS sodium_plus_windows
    COMMENT "Packaging Sodium+ for LeviLauncher Windows GDK"
    VERBATIM
)
