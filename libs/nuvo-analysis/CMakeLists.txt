# nuvo-analysis: NuvoDeck's and Mode Match's analysis code in one place, plus the sample-specific stages
# (NUVOCRATE_PLAN.md section 3). juce_core / juce_audio_basics / juce_audio_formats and std only.
add_library(nuvo_analysis INTERFACE)
target_include_directories(nuvo_analysis INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(nuvo_analysis SYSTEM INTERFACE ${CMAKE_SOURCE_DIR}/third_party/signalsmith)
target_sources(nuvo_analysis INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/KeyAnalyzer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ModeDetector.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SpiralAnalyzer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/OneShotPitch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SampleAnalyzer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SampleFile.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/TextMetadata.cpp)
target_link_libraries(nuvo_analysis INTERFACE juce::juce_audio_formats juce::juce_audio_basics juce::juce_core)
