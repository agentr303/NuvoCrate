# Tests (NUVOCRATE_PLAN.md section 7, "Done when").

# nuvo-analysis: the sample stages and the playback render.
juce_add_console_app(NuvoAnalysisTests PRODUCT_NAME "NuvoAnalysisTests")
target_sources(NuvoAnalysisTests PRIVATE AnalysisTests.cpp)
target_compile_definitions(NuvoAnalysisTests PRIVATE ${NC_COMMON_DEFS})
target_link_libraries(NuvoAnalysisTests PRIVATE nuvo_analysis juce::juce_audio_formats
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
add_test(NAME NuvoAnalysisTests COMMAND NuvoAnalysisTests)

# Mode Match's own test suite, unchanged, built against nuvo-analysis instead of Mode Match's copy: the shared
# library's done-when for Mode Match (its 240-loop NuvoDeck key test, the streaming port, modes, chords, YIN).
set(NC_MODEMATCH_DIR "C:/Dev/ModeMatch" CACHE PATH "Mode Match checkout, for its tests")
if(EXISTS "${NC_MODEMATCH_DIR}/tests/ModeMatchTests.cpp")
    juce_add_console_app(ModeMatchSuiteOnNuvoAnalysis PRODUCT_NAME "ModeMatchSuiteOnNuvoAnalysis")
    target_sources(ModeMatchSuiteOnNuvoAnalysis PRIVATE "${NC_MODEMATCH_DIR}/tests/ModeMatchTests.cpp")
    target_include_directories(ModeMatchSuiteOnNuvoAnalysis BEFORE PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/modematch-compat)
    target_compile_definitions(ModeMatchSuiteOnNuvoAnalysis PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
        MM_SOURCE_DIR="${NC_MODEMATCH_DIR}")
    target_link_libraries(ModeMatchSuiteOnNuvoAnalysis PRIVATE nuvo_analysis
        PUBLIC juce::juce_recommended_config_flags)
    add_test(NAME ModeMatchSuiteOnNuvoAnalysis COMMAND ModeMatchSuiteOnNuvoAnalysis)
endif()

if(NC_BUILD_APP)
    # The app's core: library database, scanner, playback engine, link ring and server.
    juce_add_console_app(NuvoCrateCoreTests PRODUCT_NAME "NuvoCrateCoreTests")
    target_sources(NuvoCrateCoreTests PRIVATE CoreTests.cpp LinkTests.cpp TestMain.cpp ${NC_CORE_SOURCES_ABS}
        ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src/AppCore.cpp)
    target_include_directories(NuvoCrateCoreTests PRIVATE ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src)
    target_compile_definitions(NuvoCrateCoreTests PRIVATE ${NC_COMMON_DEFS} JUCE_STANDALONE_APPLICATION=1 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(NuvoCrateCoreTests PRIVATE nuvo_analysis nc_sqlite nc_link_shared juce::juce_audio_utils juce::juce_cryptography
        PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
    add_test(NAME NuvoCrateCoreTests COMMAND NuvoCrateCoreTests)
endif()

if(NC_BUILD_APP AND NC_BUILD_LINK)
    # The built VST3, hosted the way a DAW hosts it, against the app's Link server.
    juce_add_console_app(NuvoCrateLinkPluginTests PRODUCT_NAME "NuvoCrateLinkPluginTests")
    target_sources(NuvoCrateLinkPluginTests PRIVATE LinkPluginTests.cpp
        ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src/ui/Widgets.cpp
        ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src/ui/LookAndFeel.cpp
        ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src/core/PlaybackEngine.cpp
        ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src/core/LinkServer.cpp)
    target_include_directories(NuvoCrateLinkPluginTests PRIVATE ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src)
    target_compile_definitions(NuvoCrateLinkPluginTests PRIVATE ${NC_COMMON_DEFS} JUCE_STANDALONE_APPLICATION=1
        JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_PLUGINHOST_VST3=1
        NC_LINK_VST3_PATH="${CMAKE_BINARY_DIR}/plugins/link/NuvoCrateLink_artefacts/$<CONFIG>/VST3/NuvoCrate Link.vst3")
    target_link_libraries(NuvoCrateLinkPluginTests PRIVATE nc_ui_assets nuvo_analysis nc_link_shared juce::juce_audio_utils
        PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
    add_dependencies(NuvoCrateLinkPluginTests NuvoCrateLink_VST3)
    add_test(NAME NuvoCrateLinkPluginTests COMMAND NuvoCrateLinkPluginTests)
endif()
