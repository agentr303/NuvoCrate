# NuvoCrate, the app (NUVOCRATE_PLAN.md sections 3-5).

juce_add_gui_app(NuvoCrate
    PRODUCT_NAME "NuvoCrate"
    COMPANY_NAME "NuvoCrate"
    VERSION ${PROJECT_VERSION}
    BUNDLE_ID "app.nuvocrate.NuvoCrate")

target_sources(NuvoCrate PRIVATE
    src/Main.cpp
    src/AppCore.cpp
    src/ui/LookAndFeel.cpp
    src/ui/Widgets.cpp
    src/ui/TopBar.cpp
    src/ui/BrowseView.cpp
    src/ui/EditView.cpp
    src/ui/SettingsPanel.cpp
    src/ui/MainComponent.cpp
    ${NC_CORE_SOURCES_ABS})

target_include_directories(NuvoCrate PRIVATE src)
target_compile_definitions(NuvoCrate PRIVATE ${NC_COMMON_DEFS} JUCE_APPLICATION_NAME_STRING="NuvoCrate"
    JUCE_APPLICATION_VERSION_STRING="${PROJECT_VERSION}" JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(NuvoCrate PRIVATE nc_ui_assets nuvo_analysis nc_sqlite nc_link_shared
    juce::juce_audio_utils juce::juce_cryptography
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)
