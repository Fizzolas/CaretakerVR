# CaretakerVR -- Dual-DLL UEVR Plugin for The Last Caretaker (UE 5.8.2, D3D12)
#
# Targets:
#   CaretakerVR.dll       -- thin permanent UEVR proxy loader (src/loader/loader.cpp)
#   CaretakerVR_Core.dll  -- hot-reloadable VR engine & interaction core
#
# Build (x64 only):
#   cmake -S . -B build -G "Visual Studio 17 2022" -A x64
#   cmake --build build --config Release
#   -> build/Release/CaretakerVR.dll
#   -> build/Release/CaretakerVR_Core.dll
#
# Tests (headless, no headset):
#   cmake -S . -B build-tests -G "Visual Studio 17 2022" -A x64 -DCVR_BUILD_TESTS=ON
#   cmake --build build-tests --config Release
#   ctest --test-dir build-tests -C Release --output-on-failure

cmake_minimum_required(VERSION 3.21)

project(CaretakerVR
    VERSION 0.5.2
    DESCRIPTION "Swappable native-VR UEVR plugin for The Last Caretaker"
    LANGUAGES CXX)

option(CVR_BUILD_TESTS "Build the headless test suites" OFF)
set(CVR_VERSION "0.5.2" CACHE STRING "Version string compiled into the plugin")

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(WARNING "CaretakerVR is x64 only; use -A x64 with the Visual Studio generator.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/W4 /permissive- /EHsc /utf-8 /Zc:__cplusplus /MP /wd4100)
endif()

# ---------------------------------------------------------------------------
# Target 1: CaretakerVR.dll (permanent UEVR proxy loader with hot-reload)
# ---------------------------------------------------------------------------
add_library(CaretakerVR SHARED
    "${CMAKE_CURRENT_SOURCE_DIR}/src/loader/loader.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/seh.cpp")

target_include_directories(CaretakerVR
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_compile_definitions(CaretakerVR
    PUBLIC  CVR_VERSION="${CVR_VERSION}"
    PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 _CRT_SECURE_NO_WARNINGS)

set_target_properties(CaretakerVR PROPERTIES
    OUTPUT_NAME "CaretakerVR"
    PREFIX ""
    SUFFIX ".dll"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>"
    PDB_OUTPUT_DIRECTORY     "${CMAKE_BINARY_DIR}/$<CONFIG>"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/Release"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_BINARY_DIR}/Debug"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_BINARY_DIR}/RelWithDebInfo"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL     "${CMAKE_BINARY_DIR}/MinSizeRel")

if(WIN32)
    target_link_libraries(CaretakerVR PRIVATE kernel32 user32)
endif()

# ---------------------------------------------------------------------------
# Target 2: CaretakerVR_Core.dll (hot-reloadable VR core)
# ---------------------------------------------------------------------------
file(GLOB_RECURSE CVR_CORE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/math/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/rig/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/interaction/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/introspect/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/diag/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/bind/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/plugin/*.cpp")
list(SORT CVR_CORE_SOURCES)

add_library(CaretakerVR_Core SHARED ${CVR_CORE_SOURCES})

target_include_directories(CaretakerVR_Core
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_compile_definitions(CaretakerVR_Core
    PUBLIC  CVR_VERSION="${CVR_VERSION}"
    PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 _CRT_SECURE_NO_WARNINGS)

set_target_properties(CaretakerVR_Core PROPERTIES
    OUTPUT_NAME "CaretakerVR_Core"
    PREFIX ""
    SUFFIX ".dll"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>"
    PDB_OUTPUT_DIRECTORY     "${CMAKE_BINARY_DIR}/$<CONFIG>"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/Release"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_BINARY_DIR}/Debug"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_BINARY_DIR}/RelWithDebInfo"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL     "${CMAKE_BINARY_DIR}/MinSizeRel")

if(WIN32)
    target_link_libraries(CaretakerVR_Core PRIVATE kernel32 user32 ws2_32)
endif()

# ---------------------------------------------------------------------------
# Target 3: CaretakerVR_XRCheck.exe (native OpenXR HMD preflight gate)
# ---------------------------------------------------------------------------
add_executable(CaretakerVR_XRCheck
    "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/xr_check.cpp")

target_compile_definitions(CaretakerVR_XRCheck
    PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 _CRT_SECURE_NO_WARNINGS)

set_target_properties(CaretakerVR_XRCheck PROPERTIES
    OUTPUT_NAME "CaretakerVR_XRCheck"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>"
    PDB_OUTPUT_DIRECTORY     "${CMAKE_BINARY_DIR}/$<CONFIG>"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/Release"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_BINARY_DIR}/Debug"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_BINARY_DIR}/RelWithDebInfo"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL     "${CMAKE_BINARY_DIR}/MinSizeRel")

if(WIN32)
    target_link_libraries(CaretakerVR_XRCheck PRIVATE kernel32)
endif()

# ---------------------------------------------------------------------------
# Target 4: CaretakerVR_Inject.exe (silent headless DLL injector, zero UEVR GUI)
# ---------------------------------------------------------------------------
add_executable(CaretakerVR_Inject
    "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/inject.cpp")

target_compile_definitions(CaretakerVR_Inject
    PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 _CRT_SECURE_NO_WARNINGS)

set_target_properties(CaretakerVR_Inject PROPERTIES
    OUTPUT_NAME "CaretakerVR_Inject"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>"
    PDB_OUTPUT_DIRECTORY     "${CMAKE_BINARY_DIR}/$<CONFIG>"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/Release"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_BINARY_DIR}/Debug"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_BINARY_DIR}/RelWithDebInfo"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL     "${CMAKE_BINARY_DIR}/MinSizeRel")

if(WIN32)
    target_link_libraries(CaretakerVR_Inject PRIVATE kernel32)
endif()

# ---------------------------------------------------------------------------
# Tests (optional, headless)
# ---------------------------------------------------------------------------
if(CVR_BUILD_TESTS)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
        enable_testing()
        add_subdirectory(tests)
    else()
        message(WARNING "CVR_BUILD_TESTS=ON but tests/CMakeLists.txt does not exist yet; skipping tests.")
    endif()
endif()

message(STATUS "CaretakerVR ${CVR_VERSION}: Dual-DLL (Loader + Core) -> ${CMAKE_BINARY_DIR}/Release/")
