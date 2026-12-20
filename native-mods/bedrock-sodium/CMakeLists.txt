cmake_minimum_required(VERSION 3.22)
project(bedrock_sodium LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT ANDROID)
    message(FATAL_ERROR "Bedrock Sodium must be built with the Android NDK toolchain.")
endif()

if(NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "This build targets arm64-v8a only; got ${CMAKE_ANDROID_ARCH_ABI}.")
endif()

set(MOD_ID "bedrock_sodium")
set(MOD_NAME "Sodium+")
set(MOD_AUTHOR "Instant UI Project")
set(MOD_VERSION "1.0.6")
set(MOD_MINECRAFT_VERSIONS [=[["1.26.7*"]]=])

set(PRELOADER_ANDROID_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/preloader"
    CACHE PATH "Path to LiteLDev/preloader-android")

if(NOT EXISTS "${PRELOADER_ANDROID_ROOT}/CMakeLists.txt")
    message(FATAL_ERROR
        "Missing LeviLauncher preloader source at ${PRELOADER_ANDROID_ROOT}. "
        "The GitHub workflow checks it out before configuring this project.")
endif()

if(NOT TARGET preloader)
    add_subdirectory("${PRELOADER_ANDROID_ROOT}" "${CMAKE_BINARY_DIR}/_preloader_android")
endif()

set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out/${CMAKE_ANDROID_ARCH_ABI}")

add_library(bedrock_sodium SHARED
    src/main.cpp
    src/mod/BedrockSodium.cpp
    src/optimizer/DeviceProfile.cpp
    src/optimizer/NativeRenderOptimizations.cpp
)

target_include_directories(bedrock_sodium PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${PRELOADER_ANDROID_ROOT}/include"
    # Config.hpp is header-only and includes these preloader FetchContent dependencies.
    "${CMAKE_BINARY_DIR}/_deps/boost_pfr-src/include"
    "${CMAKE_BINARY_DIR}/_deps/magic_enum-src/include"
    "${CMAKE_BINARY_DIR}/_deps/nlohmann_json-src/include"
)

target_compile_options(bedrock_sodium PRIVATE
    $<$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>:-Wall -Wextra -Wpedantic -fvisibility=hidden -fvisibility-inlines-hidden>
)

target_link_options(bedrock_sodium PRIVATE
    "-Wl,-z,max-page-size=16384"
)

find_library(ANDROID_LOG_LIB log REQUIRED)
find_library(ANDROID_EGL_LIB EGL REQUIRED)
find_library(ANDROID_GLES_LIB GLESv3 REQUIRED)
find_library(ANDROID_LIB android REQUIRED)

target_link_libraries(bedrock_sodium PRIVATE
    preloader
    "${ANDROID_LOG_LIB}"
    "${ANDROID_EGL_LIB}"
    "${ANDROID_GLES_LIB}"
    "${ANDROID_LIB}"
    ${CMAKE_DL_LIBS}
)

if(NOT CMAKE_STRIP)
    message(FATAL_ERROR "Android NDK CMAKE_STRIP tool was not configured.")
endif()

add_custom_command(TARGET bedrock_sodium POST_BUILD
    COMMAND "${CMAKE_STRIP}" --strip-unneeded "$<TARGET_FILE:bedrock_sodium>"
    COMMENT "Stripping Bedrock Sodium native library"
    VERBATIM
)

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json.in"
    "${CMAKE_CURRENT_BINARY_DIR}/manifest.json"
    @ONLY
)

set(LEVI_PACKAGE_ROOT "${CMAKE_CURRENT_BINARY_DIR}/package")
set(LEVI_PACKAGE_MOD_DIR "${LEVI_PACKAGE_ROOT}/${MOD_ID}")
set(LEVI_PACKAGE_FILE "${CMAKE_CURRENT_BINARY_DIR}/sodium-plus-v1-arm64-v8a.levipack")

add_custom_target(levi_package
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${LEVI_PACKAGE_ROOT}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${LEVI_PACKAGE_MOD_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:bedrock_sodium>" "${LEVI_PACKAGE_MOD_DIR}/libbedrock_sodium.so"
    COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_BINARY_DIR}/manifest.json" "${LEVI_PACKAGE_MOD_DIR}/manifest.json"
    COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_SOURCE_DIR}/icon.png" "${LEVI_PACKAGE_MOD_DIR}/icon.png"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${LEVI_PACKAGE_MOD_DIR}/config"
    COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_SOURCE_DIR}/config/config.json" "${LEVI_PACKAGE_MOD_DIR}/config/config.json"
    COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_SOURCE_DIR}/config/config.schema.json" "${LEVI_PACKAGE_MOD_DIR}/config/config.schema.json"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${LEVI_PACKAGE_MOD_DIR}/licenses"
    COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_SOURCE_DIR}/../../LICENSES/MIT-native-rendering-code.txt" "${LEVI_PACKAGE_MOD_DIR}/licenses/MIT-native-rendering-code.txt"
    COMMAND "${CMAKE_COMMAND}" -E chdir "${LEVI_PACKAGE_ROOT}" "${CMAKE_COMMAND}" -E tar "cf" "${LEVI_PACKAGE_FILE}" --format=zip "${MOD_ID}"
    DEPENDS bedrock_sodium
    COMMENT "Packaging Bedrock Sodium for LeviLauncher"
    VERBATIM
)
