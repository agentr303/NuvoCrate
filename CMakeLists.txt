cmake_minimum_required(VERSION 3.24)

# macOS: 11 (Big Sur) or later, the first with Apple silicon. Pass -DCMAKE_OSX_ARCHITECTURES=arm64 for Apple silicon.
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS")

project(NuvoCrate VERSION 0.1.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Link the MSVC runtime statically so the app and the plugin load on PCs without the VC++ Redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Product naming in one place (NUVOCRATE_PLAN.md section 9: "NuvoCrate" for now, trademark check before release).
set(NC_PRODUCT_NAME "NuvoCrate" CACHE STRING "App name")
set(NC_LINK_NAME "NuvoCrate Link" CACHE STRING "Plugin name shown in hosts")
set(NC_COMPANY_NAME "NuvoCrate" CACHE STRING "Manufacturer name shown in hosts")

option(NC_BUILD_APP "Build the NuvoCrate app" ON)
option(NC_BUILD_LINK "Build NuvoCrate Link (VST3)" ON)
option(NC_BUILD_TESTS "Build the tests" ON)

# JUCE 9.0.1, as NuvoDeck and Mode Match. NuvoDeck's checkout is reused when present (no download).
include(FetchContent)
set(_nc_nuvo_juce "C:/Dev/NuvoDeck/build/_deps/juce-src")
if(NOT DEFINED FETCHCONTENT_SOURCE_DIR_JUCE AND EXISTS "${_nc_nuvo_juce}/CMakeLists.txt")
    set(FETCHCONTENT_SOURCE_DIR_JUCE "${_nc_nuvo_juce}" CACHE PATH "Local JUCE checkout")
endif()
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        9.0.1
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(JUCE)

# ---------------------------------------------------------------------------------------------------------------
# nuvo-analysis: the shared analysis library (NUVOCRATE_PLAN.md section 3). An INTERFACE target: its sources are
# compiled into each product, as Mode Match compiles its analysis code, so JUCE's modules are never built twice.
# ---------------------------------------------------------------------------------------------------------------
add_subdirectory(libs/nuvo-analysis)

# SQLite (public domain), vendored amalgamation 3.54.1, with FTS5.
add_library(nc_sqlite STATIC third_party/sqlite/sqlite3.c)
target_include_directories(nc_sqlite SYSTEM PUBLIC third_party/sqlite)
target_compile_definitions(nc_sqlite PRIVATE
    SQLITE_ENABLE_FTS5=1 SQLITE_DQS=0 SQLITE_THREADSAFE=1 SQLITE_DEFAULT_WAL_SYNCHRONOUS=1
    SQLITE_OMIT_LOAD_EXTENSION=1 SQLITE_DEFAULT_FOREIGN_KEYS=1)
if(MSVC)
    target_compile_options(nc_sqlite PRIVATE /W0)
endif()

# The app <-> plugin protocol and shared-memory ring (header-only; used by both and the tests).
add_library(nc_link_shared INTERFACE)
target_include_directories(nc_link_shared INTERFACE shared/include)

set(NC_COMMON_DEFS JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0
    NC_VERSION_STRING="${PROJECT_VERSION}" NC_PRODUCT_NAME="${NC_PRODUCT_NAME}")

# The library core (database, scanner, analysis pool, playback engine, link server): no UI, so the tests link it too.
set(NC_CORE_SOURCES
    apps/nuvocrate/src/core/LibraryDatabase.cpp
    apps/nuvocrate/src/core/Scanner.cpp
    apps/nuvocrate/src/core/PlaybackEngine.cpp
    apps/nuvocrate/src/core/LinkServer.cpp
    apps/nuvocrate/src/core/Session.cpp)
list(TRANSFORM NC_CORE_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/" OUTPUT_VARIABLE NC_CORE_SOURCES_ABS)

# NuvoDeck's typeface, Inter (SIL OFL 1.1), for the app and the plugin.
if(NC_BUILD_APP OR NC_BUILD_LINK)
    juce_add_binary_data(nc_ui_assets SOURCES
        apps/nuvocrate/assets/fonts/Inter-Regular.ttf
        apps/nuvocrate/assets/fonts/Inter-Medium.ttf
        apps/nuvocrate/assets/fonts/Inter-SemiBold.ttf
        apps/nuvocrate/assets/fonts/Inter-Bold.ttf)
endif()

if(NC_BUILD_APP)
    add_subdirectory(apps/nuvocrate)
endif()
if(NC_BUILD_LINK)
    add_subdirectory(plugins/link)
endif()

# nuvocrate-cli: analyse files and folders, score a labelled set (phase 0).
juce_add_console_app(nuvocrate_cli PRODUCT_NAME "nuvocrate-cli")
target_sources(nuvocrate_cli PRIVATE tools/NuvoCrateCli.cpp)
target_compile_definitions(nuvocrate_cli PRIVATE ${NC_COMMON_DEFS})
target_link_libraries(nuvocrate_cli PRIVATE nuvo_analysis juce::juce_audio_formats
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

if(NC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
