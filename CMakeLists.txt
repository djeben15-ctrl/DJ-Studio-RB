cmake_minimum_required(VERSION 3.22)

project(DJStudioRB VERSION 0.1.0 LANGUAGES C CXX OBJCXX)

option(RB_SMART_MIX_ONLY "Build only the independent assistant" OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 17)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13" CACHE STRING "Minimum macOS version")

set(JUCE_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(JUCE_BUILD_EXTRAS OFF CACHE BOOL "" FORCE)

include(FetchContent)

FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.6
)

FetchContent_MakeAvailable(JUCE)

# SoundTouch provides pitch-preserving tempo changes for Master Tempo / Key Lock.
set(SOUNDSTRETCH OFF CACHE BOOL "" FORCE)
set(OPENMP OFF CACHE BOOL "" FORCE)
set(INTEGER_SAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    SoundTouch
    GIT_REPOSITORY https://github.com/RTE-Dev/soundtouch.git
    GIT_TAG 3e2a9e1d5c381bf6cf597c3050fbb8a2aa97fa49
)
FetchContent_MakeAvailable(SoundTouch)

if(TARGET SoundTouch)
    target_compile_definitions(SoundTouch PUBLIC SOUNDTOUCH_FLOAT_SAMPLES)
endif()

if(NOT RB_SMART_MIX_ONLY)
# Rubber Band provides the real-time time-stretch engine for KEY LOCK.
# It is incorporated via its supported single-file build under GPL-2.0-or-later.
FetchContent_Declare(
    RubberBand
    GIT_REPOSITORY https://github.com/breakfastquay/rubberband.git
    GIT_TAG e4296ac80b1170018a110bc326fd0d45a0eb27d6
)
FetchContent_GetProperties(RubberBand)
if(NOT rubberband_POPULATED)
    FetchContent_Populate(RubberBand)
endif()

# The single-file build uses Apple's Accelerate/vDSP implementation on macOS.
# Keep Rubber Band source files in their upstream tree so relative includes work.
# The app links Accelerate below.
juce_add_gui_app(DJStudioRB
    PRODUCT_NAME "DJ Studio RB"
    COMPANY_NAME "DJ Studio RB"
    BUNDLE_ID "com.djstudiorb.app"
)

target_sources(DJStudioRB
    PRIVATE
        Source/Main.cpp
        ${rubberband_SOURCE_DIR}/single/RubberBandSingle.cpp
)

target_include_directories(DJStudioRB PRIVATE
    ${rubberband_SOURCE_DIR}
)

target_compile_definitions(DJStudioRB
    PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        SOUNDTOUCH_FLOAT_SAMPLES
)

target_link_libraries(DJStudioRB
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_devices
        juce::juce_dsp
        SoundTouch
        "-framework Accelerate"
)

endif()

# RB Smart Mix is a separate desktop application. It shares the recommendation
# engine with DJ Studio RB but runs in its own process and window.
juce_add_gui_app(RBSmartMix
    PRODUCT_NAME "RB Smart Mix Universal"
    COMPANY_NAME "DJ Studio RB"
    BUNDLE_ID "com.djstudiorb.smartmix.universal"
)

juce_add_binary_data(RBSmartMixHits
    NAMESPACE RBHitsData
    HEADER_NAME RBHitsData.h
    SOURCES Resources/billboard_hits.csv Resources/spotify_release_hits.csv
)

target_sources(RBSmartMix
    PRIVATE
        Source/LiveAssistMain.cpp
        Source/LegacyDeckReader.mm
        Source/MixxxTrackReader.mm
        Source/DJVideoAudio.mm
)

target_compile_definitions(RBSmartMix
    PRIVATE
        RB_SMART_MIX_BUNDLED=1
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        SOUNDTOUCH_FLOAT_SAMPLES
)

target_link_libraries(RBSmartMix
    PRIVATE
        RBSmartMixHits
        juce::juce_audio_utils
        juce::juce_dsp
        SoundTouch
        "-framework ApplicationServices"
        "-framework AppKit"
        "-framework AVFoundation"
        "-framework CoreMedia"
        "-framework AudioToolbox"
        sqlite3
)
