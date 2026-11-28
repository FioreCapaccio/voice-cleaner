cmake_minimum_required(VERSION 3.22)

project(VoiceCleaner VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(APPLE)
    set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "" FORCE) # shortcut: solo Apple Silicon; per Mac Intel aggiungere x86_64
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "" FORCE)
endif()

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        8.0.9
    GIT_SHALLOW    ON)
FetchContent_MakeAvailable(JUCE)

# RNNoise (BSD-3, copiato in third_party/): pulizia dal rumore del motore Match Mic
add_library(rnnoise STATIC
    third_party/rnnoise/src/denoise.c
    third_party/rnnoise/src/celt_lpc.c
    third_party/rnnoise/src/kiss_fft.c
    third_party/rnnoise/src/pitch.c
    third_party/rnnoise/src/rnn.c
    third_party/rnnoise/src/rnn_data.c)
target_include_directories(rnnoise PUBLIC third_party/rnnoise/include PRIVATE third_party/rnnoise/src)
target_compile_definitions(rnnoise PRIVATE _USE_MATH_DEFINES) # M_PI su MSVC
set_target_properties(rnnoise PROPERTIES POSITION_INDEPENDENT_CODE ON)

juce_add_gui_app(VoiceCleaner
    PRODUCT_NAME "Voice Cleaner"
    VERSION 1.0.0
    BUNDLE_VERSION 1.0.0
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Resources/icon.png"
    COMPANY_NAME "Arotron"
    BUNDLE_ID "com.arotron.voicecleaner"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Voice Cleaner usa il microfono per pulire la voce in tempo reale.")

juce_generate_juce_header(VoiceCleaner)

target_sources(VoiceCleaner PRIVATE
    Source/Main.cpp
    Source/AudioEngine.cpp
    Source/MainComponent.cpp
    Source/matchmic/MatchMicEngine.cpp
    Source/matchmic/ChainRender.cpp)

# Nome del dispositivo audio predefinito: CoreAudio su Mac, il gestore dispositivi di JUCE altrove
if(APPLE)
    target_sources(VoiceCleaner PRIVATE Source/SystemAudio.cpp)
else()
    target_sources(VoiceCleaner PRIVATE Source/SystemAudioGeneric.cpp)
endif()

target_compile_definitions(VoiceCleaner PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=0
    JUCE_MODAL_LOOPS_PERMITTED=0)

target_link_libraries(VoiceCleaner
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_gui_extra
        juce::juce_dsp
        rnnoise
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

target_sources(VoiceCleaner PRIVATE Source/ThreeBandEq.h Source/WaveformPeaks.h Source/RecordingPlayer.h)

# AudioClean Pro integrato: il motore Rust (audioclean/, stesso dsp.rs del progetto AudioClean Pro) diventa una
# libreria statica che l'app chiama direttamente (Source/audioclean/AudioCleanFx.h). Serve cargo (https://rustup.rs).
find_program(CARGO cargo HINTS "$ENV{HOME}/.cargo/bin" "$ENV{USERPROFILE}/.cargo/bin" REQUIRED)
set(AUDIOCLEAN_SRC "${CMAKE_CURRENT_SOURCE_DIR}/audioclean")
set(AUDIOCLEAN_CARGO "${CMAKE_BINARY_DIR}/audioclean-cargo")
if(WIN32)
    set(AUDIOCLEAN_LIB "${AUDIOCLEAN_CARGO}/release/audioclean_core.lib")
    set(AUDIOCLEAN_SYSLIBS ntdll userenv ws2_32 dbghelp synchronization bcrypt) # da `cargo rustc -- --print native-static-libs`
else()
    set(AUDIOCLEAN_LIB "${AUDIOCLEAN_CARGO}/release/libaudioclean_core.a")
    set(AUDIOCLEAN_SYSLIBS $<$<PLATFORM_ID:Darwin>:iconv>)
endif()
add_custom_target(audioclean_core
    COMMAND "${CARGO}" build --release --lib --manifest-path "${AUDIOCLEAN_SRC}/Cargo.toml" --target-dir "${AUDIOCLEAN_CARGO}"
    BYPRODUCTS "${AUDIOCLEAN_LIB}"
    WORKING_DIRECTORY "${AUDIOCLEAN_SRC}"
    USES_TERMINAL
    COMMENT "AudioClean Pro (cargo build)")
add_dependencies(VoiceCleaner audioclean_core)
target_link_libraries(VoiceCleaner PRIVATE "${AUDIOCLEAN_LIB}" ${AUDIOCLEAN_SYSLIBS})

# Prova da riga di comando del motore Match Mic (stesso codice dell'app)
juce_add_console_app(matchmic_test PRODUCT_NAME "matchmic_test")
juce_generate_juce_header(matchmic_test)
target_sources(matchmic_test PRIVATE tools/matchmic_test.cpp Source/matchmic/MatchMicEngine.cpp)
target_compile_definitions(matchmic_test PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(matchmic_test
    PRIVATE juce::juce_audio_utils juce::juce_dsp rnnoise
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
