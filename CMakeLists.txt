cmake_minimum_required(VERSION 3.16)

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" LAZPLOT_VERSION LIMIT_COUNT 1)
string(STRIP "${LAZPLOT_VERSION}" LAZPLOT_VERSION)

project(lazplot VERSION ${LAZPLOT_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(LAZPLOT_BUILD_TESTS "Build lazplot pure C++17 unit tests" ON)
option(LAZPLOT_BUILD_GUI "Build lazplot GUI executable (links lazcpp SDK)" ON)
option(LAZPLOT_USE_EMBEDDED "Link lazcpp::sdk_embedded for single-file standalone executable" ON)
set(LAZPLOT_LAZCPP_VERSION "1.0.2" CACHE STRING "lazcpp Release version to fetch if local SDK is not found")
set(LAZPLOT_LINUX_WS "qt5" CACHE STRING "Linux lazcpp widgetset when fetching Release archive (qt5|qt6|gtk2)")

if(MSVC AND LAZPLOT_BUILD_GUI AND LAZPLOT_USE_EMBEDDED)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

find_package(Threads REQUIRED)

# Pure C++17 core engine (zero GUI / zero third-party dependencies)
add_library(lazplot_core STATIC
    src/core/CsvRecorder.cpp
    src/core/AppConfig.cpp
    src/core/I18n.cpp
    src/core/Engine.cpp
    src/parser/AsciiParser.cpp
    src/parser/BinaryParser.cpp
    src/parser/FramedParser.cpp
    src/transport/DemoTransport.cpp
    src/transport/SerialTransport.cpp
    src/transport/SerialBaudLinux.cpp
    src/transport/NetTransport.cpp
)

target_include_directories(lazplot_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(lazplot_core PUBLIC Threads::Threads)

if(WIN32)
    target_compile_definitions(lazplot_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601)
    target_link_libraries(lazplot_core PUBLIC ws2_32 advapi32)
elseif(APPLE)
    target_link_libraries(lazplot_core PUBLIC "-framework CoreFoundation")
endif()

if(MSVC)
    target_compile_options(lazplot_core PRIVATE /W4 /WX /utf-8 /permissive-)
    target_compile_definitions(lazplot_core PUBLIC _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(lazplot_core PRIVATE -Wall -Wextra -Werror -Wpedantic)
endif()

if(LAZPLOT_BUILD_TESTS)
    enable_testing()

    macro(lazplot_add_test target_name src_file)
        add_executable(${target_name} ${src_file})
        target_link_libraries(${target_name} PRIVATE lazplot_core)
        if(MSVC)
            target_compile_options(${target_name} PRIVATE /W4 /WX /utf-8 /permissive-)
        else()
            target_compile_options(${target_name} PRIVATE -Wall -Wextra -Werror -Wpedantic)
        endif()
        add_test(NAME ${target_name} COMMAND ${target_name})
    endmacro()

    lazplot_add_test(test_parsers   tests/test_parsers.cpp)
    lazplot_add_test(test_buffers   tests/test_buffers.cpp)
    lazplot_add_test(test_engine    tests/test_engine.cpp)
    lazplot_add_test(test_transport tests/test_transport.cpp)
endif()

if(LAZPLOT_BUILD_GUI)
    # 1. Locate lazcpp SDK: CMAKE_PREFIX_PATH -> sibling ../lazcpp/build/sdk -> FetchContent official Release
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../lazcpp/build/sdk/lazcppConfig.cmake")
        list(APPEND CMAKE_PREFIX_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../lazcpp/build/sdk")
    endif()

    find_package(lazcpp CONFIG QUIET)

    if(NOT lazcpp_FOUND)
        include(FetchContent)
        set(_LAZCPP_URL "")
        string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _LAZCPP_PROC)
        if(WIN32)
            set(_LAZCPP_URL "https://github.com/pivcc/lazcpp/releases/download/v${LAZPLOT_LAZCPP_VERSION}/lazcpp-v${LAZPLOT_LAZCPP_VERSION}-win64-win32.zip")
        elseif(APPLE)
            if(_LAZCPP_PROC MATCHES "arm64|aarch64")
                set(_LAZCPP_ARCH "arm64")
            else()
                set(_LAZCPP_ARCH "x64")
            endif()
            set(_LAZCPP_URL "https://github.com/pivcc/lazcpp/releases/download/v${LAZPLOT_LAZCPP_VERSION}/lazcpp-v${LAZPLOT_LAZCPP_VERSION}-macos-${_LAZCPP_ARCH}-cocoa.tar.gz")
        else()
            if(_LAZCPP_PROC MATCHES "arm64|aarch64")
                set(_LAZCPP_ARCH "arm64")
            else()
                set(_LAZCPP_ARCH "x64")
            endif()
            set(_LAZCPP_URL "https://github.com/pivcc/lazcpp/releases/download/v${LAZPLOT_LAZCPP_VERSION}/lazcpp-v${LAZPLOT_LAZCPP_VERSION}-linux-${_LAZCPP_ARCH}-${LAZPLOT_LINUX_WS}.tar.gz")
        endif()

        message(STATUS "Fetching lazcpp v${LAZPLOT_LAZCPP_VERSION} SDK from ${_LAZCPP_URL}")
        FetchContent_Declare(lazcpp_sdk URL "${_LAZCPP_URL}")
        FetchContent_MakeAvailable(lazcpp_sdk)
        find_package(lazcpp CONFIG REQUIRED PATHS "${lazcpp_sdk_SOURCE_DIR}" NO_DEFAULT_PATH)
    endif()

    # 2. Generate embedded MainForm.lfm byte-array header (avoids MSVC C2026 string literal limit)
    set(EMBEDDED_LFM_HDR "${CMAKE_CURRENT_BINARY_DIR}/generated/EmbeddedMainFormLfm.hpp")
    add_custom_command(
        OUTPUT "${EMBEDDED_LFM_HDR}"
        COMMAND "${CMAKE_COMMAND}"
            "-DINPUT_LFM=${CMAKE_CURRENT_SOURCE_DIR}/forms/MainForm.lfm"
            "-DOUTPUT_HDR=${EMBEDDED_LFM_HDR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/embed_lfm.cmake"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/forms/MainForm.lfm"
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/embed_lfm.cmake"
        COMMENT "Embedding forms/MainForm.lfm as C++17 byte array"
        VERBATIM
    )

    add_executable(lazplot WIN32
        src/ui/main.cpp
        src/ui/MainController.cpp
        src/ui/PlotRenderer.cpp
        "${EMBEDDED_LFM_HDR}"
    )

    target_include_directories(lazplot PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
    )

    if(LAZPLOT_USE_EMBEDDED AND TARGET lazcpp::sdk_embedded)
        target_link_libraries(lazplot PRIVATE lazplot_core lazcpp::sdk_embedded)
    else()
        target_link_libraries(lazplot PRIVATE lazplot_core lazcpp::sdk_import)
    endif()

    lazcpp_configure_app(lazplot)

    if(WIN32)
        target_link_libraries(lazplot PRIVATE shell32)
    endif()

    if(MSVC)
        # Keep main() entry point under WIN32 subsystem + static /MT for single-file portability
        target_link_options(lazplot PRIVATE /ENTRY:mainCRTStartup)
        target_compile_options(lazplot PRIVATE /W4 /WX /utf-8 /permissive-)
    else()
        target_compile_options(lazplot PRIVATE -Wall -Wextra -Werror)
        if(MINGW AND LAZPLOT_USE_EMBEDDED)
            target_link_options(lazplot PRIVATE -static -static-libgcc -static-libstdc++)
        endif()
        if(UNIX AND NOT APPLE)
            if(LAZPLOT_LINUX_WS STREQUAL "gtk2")
                target_compile_definitions(lazplot PRIVATE LAZPLOT_LINUX_WS_GTK2=1)
            endif()
        endif()
    endif()
endif()
