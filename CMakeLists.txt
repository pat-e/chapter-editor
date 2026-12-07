cmake_minimum_required(VERSION 3.16)

project(MKVChapterEditor VERSION 3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Qt6 6.2 REQUIRED COMPONENTS Widgets OpenGL OpenGLWidgets)
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
pkg_check_modules(LIBAV REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil)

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

# GUI-independent core: chapter model, XML import/export, process handling, keyframe index.
add_library(chapter_core STATIC
    src/chapters.cpp
    src/process.cpp
    src/keyframes.cpp
)
target_include_directories(chapter_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(chapter_core PUBLIC project_options Threads::Threads PRIVATE PkgConfig::LIBAV)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
add_executable(chapter-editor WIN32
    resources/resources.qrc
    src/gui/main.cpp
    src/gui/mainwindow.cpp
    src/gui/mainwindow.hpp
    src/gui/mpvwidget.cpp
    src/gui/mpvwidget.hpp
    src/gui/timelinewidget.cpp
    src/gui/timelinewidget.hpp
    src/gui/chapterlist.cpp
    src/gui/chapterlist.hpp
    src/gui/icons.cpp
    src/gui/theme.cpp
)
if(WIN32)
    # Embeds resources/chapter-editor.ico as the .exe icon.
    enable_language(RC)
    target_sources(chapter-editor PRIVATE resources/chapter-editor.rc)
endif()
target_include_directories(chapter-editor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/gui)
target_link_libraries(chapter-editor PRIVATE
    chapter_core
    Qt6::Widgets
    Qt6::OpenGL
    Qt6::OpenGLWidgets
    PkgConfig::MPV
)

install(TARGETS chapter-editor RUNTIME DESTINATION bin)
if(UNIX AND NOT APPLE)
    install(FILES resources/chapter-editor.desktop DESTINATION share/applications)
    install(FILES resources/chapter-editor.svg DESTINATION share/icons/hicolor/scalable/apps)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(test_chapters tests/test_chapters.cpp)
    target_link_libraries(test_chapters PRIVATE chapter_core)
    add_test(NAME chapter_unit_tests COMMAND test_chapters)
endif()
