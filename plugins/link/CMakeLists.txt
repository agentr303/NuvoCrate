# NuvoCrate Link (NUVOCRATE_PLAN.md section 6): the plugin that links a DAW to NuvoCrate. VST3, and on macOS also an
# Audio Unit (Logic Pro hosts only AUs).
set(NC_LINK_FORMATS VST3)
if(APPLE)
    list(APPEND NC_LINK_FORMATS AU)
endif()

juce_add_plugin(NuvoCrateLink
    PRODUCT_NAME "NuvoCrate Link"
    COMPANY_NAME "NuvoCrate"
    BUNDLE_ID "app.nuvocrate.Link"
    VERSION ${PROJECT_VERSION}
    PLUGIN_MANUFACTURER_CODE Nvcr
    PLUGIN_CODE NcLk
    FORMATS ${NC_LINK_FORMATS}
    AU_MAIN_TYPE kAudioUnitType_Effect
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    VST3_CATEGORIES Fx Tools
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(NuvoCrateLink PRIVATE
    src/PluginProcessor.cpp
    src/PluginEditor.cpp
    src/LinkClient.cpp
    src/ListenKey.cpp
    ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src/ui/LookAndFeel.cpp
    ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src/ui/Widgets.cpp)

target_include_directories(NuvoCrateLink PRIVATE src ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src)
target_compile_definitions(NuvoCrateLink PUBLIC ${NC_COMMON_DEFS})
target_link_libraries(NuvoCrateLink PRIVATE nc_ui_assets nuvo_analysis nc_link_shared juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)

# nc_render_link_ui: draws the editor to PNGs without a DAW (tools/RenderLinkUI.cpp).
if(NC_BUILD_APP)
    juce_add_console_app(nc_render_link_ui PRODUCT_NAME "nc-render-link-ui")
    target_sources(nc_render_link_ui PRIVATE
        ${CMAKE_SOURCE_DIR}/tools/RenderLinkUI.cpp
        src/PluginProcessor.cpp src/PluginEditor.cpp src/LinkClient.cpp src/ListenKey.cpp
        ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src/ui/LookAndFeel.cpp
        ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src/ui/Widgets.cpp
        ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src/core/PlaybackEngine.cpp
        ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src/core/LinkServer.cpp)
    target_include_directories(nc_render_link_ui PRIVATE src ${CMAKE_SOURCE_DIR}/apps/nuvocrate/src)
    target_compile_definitions(nc_render_link_ui PRIVATE ${NC_COMMON_DEFS} JUCE_STANDALONE_APPLICATION=1 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(nc_render_link_ui PRIVATE nc_ui_assets nuvo_analysis nc_link_shared juce::juce_audio_utils
        PUBLIC juce::juce_recommended_config_flags)
endif()
