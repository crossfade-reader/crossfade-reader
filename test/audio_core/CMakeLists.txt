# AudioCore: decoders, container/tag parsers, DSP and the music index, built for the host.
# The vendored C file (Sonic) needs the C language, enabled in the top-level project().
# AAC: Espressif's library is ESP32 code. CROSSFADE_AAC_HOST_TEST=1 makes AacCodecEspressif.cpp (in the glob) compile
# to nothing; AacCodecDouble.cpp, in this directory, supplies a stand-in AacCodec with a fixed output pattern.
set(AUDIO_CORE_SRC ${REPO_ROOT}/lib/AudioCore/src)
file(GLOB AUDIO_CORE_CPP ${AUDIO_CORE_SRC}/*.cpp)

add_library(audio_core_vendor_c STATIC ${AUDIO_CORE_SRC}/vendor/sonic/sonic.c)
target_include_directories(audio_core_vendor_c PRIVATE ${AUDIO_CORE_SRC})
target_compile_options(audio_core_vendor_c PRIVATE -w)

add_library(audio_core STATIC ${AUDIO_CORE_CPP})
target_include_directories(audio_core PUBLIC ${AUDIO_CORE_SRC})
target_compile_definitions(audio_core PUBLIC CROSSFADE_AAC_HOST_TEST=1)
target_link_libraries(audio_core PUBLIC audio_core_vendor_c)
# Third-party single headers compiled into these two files: no warnings from them.
set_source_files_properties(${AUDIO_CORE_SRC}/Mp3Decoder.cpp ${AUDIO_CORE_SRC}/FlacDecoder.cpp PROPERTIES COMPILE_OPTIONS -w)

file(GLOB AUDIO_CORE_TESTS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_executable(AudioCoreTest ${AUDIO_CORE_TESTS})
target_include_directories(AudioCoreTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${REPO_ROOT}/src)
target_compile_definitions(AudioCoreTest PRIVATE AUDIO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
target_link_libraries(AudioCoreTest PRIVATE audio_core GTest::gtest_main Threads::Threads)
gtest_discover_tests(AudioCoreTest)
