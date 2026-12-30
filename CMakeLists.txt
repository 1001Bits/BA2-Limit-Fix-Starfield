cmake_minimum_required(VERSION 3.23)

set(NAME "BA2LimitSF")
set(VERSION 1.0.0)

set(ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(SOURCE_DIR "${ROOT_DIR}/src")

if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
    message(FATAL_ERROR "In-source builds are not supported.")
endif()

# vcpkg must be selected before project().
set(VCPKG_ROOT "$ENV{VCPKG_ROOT}" CACHE PATH "Path to the vcpkg checkout")
if(NOT VCPKG_ROOT OR NOT EXISTS "${VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake")
    message(FATAL_ERROR "Set VCPKG_ROOT to a valid vcpkg checkout.")
endif()

set(CMAKE_TOOLCHAIN_FILE
    "${VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake"
    CACHE FILEPATH "vcpkg toolchain")
set(VCPKG_TARGET_TRIPLET "x64-windows-static-md" CACHE STRING "vcpkg triplet")
set(CMAKE_MSVC_RUNTIME_LIBRARY
    "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL"
    CACHE STRING "MSVC runtime")

project(${NAME} VERSION ${VERSION} LANGUAGES CXX)

# Hook stubs are generated with xbyak and copied into SFSE's near trampoline.
set(COMMONLIB_OPTION_XBYAK ON CACHE BOOL "Enable xbyak-backed trampoline helpers" FORCE)

set(CommonLibSFPath "" CACHE PATH "Path to the patched libxse CommonLibSF tree")
if(NOT CommonLibSFPath AND EXISTS "${ROOT_DIR}/external/CommonLibSF/CMakeLists.txt")
    set(CommonLibSFPath "${ROOT_DIR}/external/CommonLibSF" CACHE PATH "" FORCE)
endif()
if(NOT CommonLibSFPath AND DEFINED ENV{CommonLibSFPath})
    set(CommonLibSFPath "$ENV{CommonLibSFPath}" CACHE PATH "" FORCE)
endif()
if(NOT EXISTS "${CommonLibSFPath}/CMakeLists.txt")
    message(FATAL_ERROR
        "Prepared CommonLibSF not found. Run tools/Prepare-CommonLibSF.ps1, "
        "set CommonLibSFPath, or place it at external/CommonLibSF.")
endif()

message(STATUS "Using CommonLibSF from ${CommonLibSFPath}")
add_subdirectory("${CommonLibSFPath}" CommonLibSF EXCLUDE_FROM_ALL)

add_library(${PROJECT_NAME} SHARED
    "${SOURCE_DIR}/ArchiveState.cpp"
    "${SOURCE_DIR}/ArchiveState.h"
    "${SOURCE_DIR}/Diagnostics.cpp"
    "${SOURCE_DIR}/Diagnostics.h"
    "${SOURCE_DIR}/Dx10Probe.cpp"
    "${SOURCE_DIR}/Dx10Probe.h"
    "${SOURCE_DIR}/GeneralProbe.cpp"
    "${SOURCE_DIR}/GeneralProbe.h"
    "${SOURCE_DIR}/Hooks.cpp"
    "${SOURCE_DIR}/Hooks.h"
    "${SOURCE_DIR}/Logging.cpp"
    "${SOURCE_DIR}/Logging.h"
    "${SOURCE_DIR}/PatchTransaction.cpp"
    "${SOURCE_DIR}/PatchTransaction.h"
    "${SOURCE_DIR}/PCH.h"
    "${SOURCE_DIR}/main.cpp")

target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_23)
target_precompile_headers(${PROJECT_NAME} PRIVATE "${SOURCE_DIR}/PCH.h")
target_include_directories(${PROJECT_NAME} PRIVATE "${SOURCE_DIR}")
target_link_libraries(${PROJECT_NAME} PRIVATE CommonLibSF::CommonLibSF)

target_compile_definitions(${PROJECT_NAME} PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN)

set_property(TARGET ${PROJECT_NAME} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)

if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE
        /MP
        /W4
        /permissive-
        /Zc:preprocessor
        /Zc:__cplusplus
        /Zi)
    target_link_options(${PROJECT_NAME} PRIVATE /DEBUG /OPT:REF /OPT:ICF)
endif()

set(PACKAGE_PLUGIN_DIR "${ROOT_DIR}/package/SFSE/Plugins")
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${PACKAGE_PLUGIN_DIR}"
    COMMAND ${CMAKE_COMMAND} -E rm -f "${PACKAGE_PLUGIN_DIR}/BA2LimitSF.ini"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:${PROJECT_NAME}>" "${PACKAGE_PLUGIN_DIR}/"
    COMMENT "Packaging ${PROJECT_NAME}"
    VERBATIM)

if(MSVC)
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_PDB_FILE:${PROJECT_NAME}>" "${PACKAGE_PLUGIN_DIR}/"
        VERBATIM)
endif()

add_custom_target(package_plugin DEPENDS ${PROJECT_NAME})

include(CTest)
if(BUILD_TESTING)
    add_executable(BA2LimitSFTests
        "${ROOT_DIR}/tests/ArchiveStateTests.cpp")
    target_compile_features(BA2LimitSFTests PRIVATE cxx_std_23)
    target_include_directories(BA2LimitSFTests PRIVATE "${SOURCE_DIR}")
    if(MSVC)
        target_compile_options(BA2LimitSFTests PRIVATE /W4 /permissive- /Zc:__cplusplus)
    endif()
    add_test(NAME ArchiveStateTests COMMAND BA2LimitSFTests)

    add_executable(BA2LimitSFDiagnosticsTests
        "${SOURCE_DIR}/Diagnostics.cpp"
        "${ROOT_DIR}/tests/DiagnosticsTests.cpp")
    target_compile_features(BA2LimitSFDiagnosticsTests PRIVATE cxx_std_23)
    target_include_directories(BA2LimitSFDiagnosticsTests PRIVATE "${SOURCE_DIR}")
    if(MSVC)
        target_compile_options(BA2LimitSFDiagnosticsTests PRIVATE
            /W4 /permissive- /Zc:__cplusplus)
    endif()
    add_test(NAME DiagnosticsTests COMMAND BA2LimitSFDiagnosticsTests)

    add_executable(BA2LimitSFGeneralProbeTests
        "${ROOT_DIR}/tests/GeneralProbeTests.cpp")
    target_compile_features(BA2LimitSFGeneralProbeTests PRIVATE cxx_std_23)
    target_include_directories(BA2LimitSFGeneralProbeTests PRIVATE "${SOURCE_DIR}")
    if(MSVC)
        target_compile_options(BA2LimitSFGeneralProbeTests PRIVATE
            /W4 /permissive- /Zc:__cplusplus)
    endif()
    add_test(NAME GeneralProbeTests COMMAND BA2LimitSFGeneralProbeTests)

    add_executable(BA2LimitSFDx10ProbeTests
        "${ROOT_DIR}/tests/Dx10ProbeTests.cpp")
    target_compile_features(BA2LimitSFDx10ProbeTests PRIVATE cxx_std_23)
    target_include_directories(BA2LimitSFDx10ProbeTests PRIVATE "${SOURCE_DIR}")
    if(MSVC)
        target_compile_options(BA2LimitSFDx10ProbeTests PRIVATE
            /W4 /permissive- /Zc:__cplusplus)
    endif()
    add_test(NAME Dx10ProbeTests COMMAND BA2LimitSFDx10ProbeTests)

    add_executable(BA2LimitSFLoggingTests
        "${SOURCE_DIR}/Logging.cpp"
        "${ROOT_DIR}/tests/LoggingTests.cpp")
    target_compile_features(BA2LimitSFLoggingTests PRIVATE cxx_std_23)
    target_include_directories(BA2LimitSFLoggingTests PRIVATE "${SOURCE_DIR}")
    target_link_libraries(BA2LimitSFLoggingTests PRIVATE CommonLibSF::CommonLibSF)
    if(MSVC)
        target_compile_options(BA2LimitSFLoggingTests PRIVATE
            /W4 /permissive- /Zc:__cplusplus)
    endif()
    add_test(NAME LoggingTests COMMAND BA2LimitSFLoggingTests)
endif()
