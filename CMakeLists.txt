cmake_minimum_required(VERSION 3.22)
project(DreamStrip VERSION 0.1.0)
set(CMAKE_CXX_STANDARD 17)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.4)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(DreamStrip
    PRODUCT_NAME "Dream Strip"
    COMPANY_NAME "Dream"
    PLUGIN_MANUFACTURER_CODE Drmm
    PLUGIN_CODE Dstp
    FORMATS AU Standalone
    COPY_PLUGIN_AFTER_BUILD TRUE)

target_sources(DreamStrip PRIVATE Main.cpp)
target_compile_definitions(DreamStrip PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(DreamStrip PRIVATE
    juce::juce_audio_utils juce::juce_dsp
    juce::juce_recommended_config_flags)
