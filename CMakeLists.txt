cmake_minimum_required(VERSION 3.24)
if(APPLE)   # one download for Apple Silicon and Intel; has to be set before project()
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
endif()
project(Keystone VERSION 1.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(keyrender tools/render.cpp)
target_include_directories(keyrender PRIVATE src)

set(JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../MetaTune/third_party/JUCE" CACHE PATH "JUCE checkout")
add_subdirectory("${JUCE_DIR}" JUCE EXCLUDE_FROM_ALL)

juce_add_plugin(Keystone
    COMPANY_NAME "deadlyAman"
    PLUGIN_MANUFACTURER_CODE Dlam
    PLUGIN_CODE Kyst
    FORMATS VST3 AU
    AU_MAIN_TYPE kAudioUnitType_Effect
    PRODUCT_NAME "Keystone"
    VST3_CATEGORIES Fx "Pitch Shift"
    NEEDS_MIDI_INPUT TRUE
    NEEDS_WEB_BROWSER FALSE
    NEEDS_CURL FALSE)

file(GLOB KEY_ASSETS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/*.jpg")
juce_add_binary_data(KeystoneAssets SOURCES ${KEY_ASSETS})
set_target_properties(KeystoneAssets PROPERTIES POSITION_INDEPENDENT_CODE TRUE)

target_sources(Keystone PRIVATE src/PluginProcessor.cpp src/PluginEditor.cpp)
target_compile_definitions(Keystone PUBLIC
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)
target_link_libraries(Keystone
    PRIVATE KeystoneAssets juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)

# offline checks: tuning, latency, state, controls and editor snapshots
juce_add_console_app(KeystoneTest)
target_sources(KeystoneTest PRIVATE tests/test.cpp)
target_include_directories(KeystoneTest PRIVATE src)
target_link_libraries(KeystoneTest PRIVATE Keystone KeystoneAssets juce::juce_audio_utils)

juce_add_console_app(HostCheck)
target_sources(HostCheck PRIVATE tests/hostcheck.cpp)
target_compile_definitions(HostCheck PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
target_link_libraries(HostCheck PRIVATE juce::juce_audio_processors juce::juce_recommended_config_flags)
