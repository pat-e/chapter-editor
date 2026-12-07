cmake_minimum_required(VERSION 3.16)

project(MKVChapterEditor CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)

option(ENABLE_SANITIZERS "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

# Shared warning (and optional sanitizer) flags for every target.
add_library(project_options INTERFACE)
target_compile_options(project_options INTERFACE
    $<$<CXX_COMPILER_ID:MSVC>:/W4>
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall;-Wextra;-Wpedantic>
)
if(ENABLE_SANITIZERS AND NOT MSVC)
    target_compile_options(project_options INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(project_options INTERFACE -fsanitize=address,undefined)
endif()

add_library(chapter_core STATIC
    src/chapters.cpp
    src/cli.cpp
    src/process.cpp
)
target_include_directories(chapter_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(chapter_core PUBLIC project_options)

add_executable(chapter-editor src/main.cpp)
target_link_libraries(chapter-editor PRIVATE
    chapter_core
    PkgConfig::MPV
    Threads::Threads
)
if(WIN32)
    # CommandLineToArgvW (UTF-8 command line on Windows).
    target_link_libraries(chapter-editor PRIVATE shell32)
endif()

install(TARGETS chapter-editor RUNTIME DESTINATION bin)

include(CTest)
if(BUILD_TESTING)
    add_executable(test_chapters tests/test_chapters.cpp)
    target_link_libraries(test_chapters PRIVATE chapter_core Threads::Threads)
    add_test(NAME chapter_unit_tests COMMAND test_chapters)
endif()
