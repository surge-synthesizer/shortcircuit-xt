
# Add a SIMDE target
add_library(simde INTERFACE)
target_include_directories(simde INTERFACE simde)
add_library(shortcircuit::simde ALIAS simde)

add_subdirectory(clap/clap EXCLUDE_FROM_ALL)
add_subdirectory(clap/clap-helpers EXCLUDE_FROM_ALL)

set(CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES TRUE CACHE BOOL "Get em")
set(CLAP_WRAPPER_DONT_ADD_TARGETS TRUE CACHE BOOL "I'll targetize")
set(CLAP_WRAPPER_BUILD_AUV2 TRUE CACHE BOOL "It's only logical")
if (APPLE)
    # BaconPaul has jack kinda installed
    set(RTAUDIO_API_JACK FALSE CACHE BOOL "Not on apple")
endif()
if (WIN32)
    set(CLAP_WRAPPER_STANDALONE_ASIO ON CACHE BOOL "Enable ASIO for Windows standalone" FORCE)
endif()
add_subdirectory(clap/clap-wrapper EXCLUDE_FROM_ALL)

add_subdirectory(sst/sst-clap-helpers)
message("Including JUCE from ${SCXT_JUCE_PATH}")
add_clap_juce_shim(JUCE_PATH ${SCXT_JUCE_PATH})


add_subdirectory(fmt EXCLUDE_FROM_ALL)
turn_off_vendored_lib_warnings(fmt)
# Modify this basedon the outcome of https://github.com/taocpp/PEGTL/issues/347
set(PEGTL_NO_STD_FILESYSTEM ON CACHE BOOL "Skip PEGTL FileSystem")
add_subdirectory(taocpp_json EXCLUDE_FROM_ALL)
if ("${CMAKE_GENERATOR_PLATFORM}" STREQUAL "arm64ec")
    target_compile_definitions(taocpp-json INTERFACE -DRYU_ONLY_64_BIT_OPS)
endif()
add_subdirectory(sqlite3-3.42.0)
turn_off_vendored_lib_warnings(sqlite3)

add_subdirectory(xiph)
set_target_properties(FLAC PROPERTIES UNITY_BUILD FALSE)
set_target_properties(FLAC++ PROPERTIES UNITY_BUILD FALSE)
if (${SCXT_USE_OPUS})
    set_target_properties(ogg opus opusfile PROPERTIES UNITY_BUILD FALSE)
endif()


add_subdirectory(eurorack)
turn_off_vendored_lib_warnings(eurorack)

add_subdirectory(sst/sst-cpputils)

# set(SST_PLUGININFRA_FILESYSTEM_FORCE_PLATFORM ON CACHE BOOL "Force platform filesystem")
set(SST_PLUGININFRA_PROVIDE_TINYXML ON CACHE BOOL "Get TinyXML")  # need this for UserDefaults
set(SST_PLUGININFRA_PROVIDE_MINIZ ON CACHE BOOL "Get MiniZ")  # need this for UserDefaults
set(SST_BASIC_BLOCKS_SIMD_OMIT_NATIVE_ALIASES ON CACHE BOOL "No Native Aliases for SCXT") # Makes ARM64EC use neon basically

add_subdirectory(sst/sst-basic-blocks)
add_subdirectory(sst/sst-plugininfra)
add_subdirectory(sst/sst-filters)
add_subdirectory(sst/sst-waveshapers)
add_subdirectory(sst/sst-effects)
add_subdirectory(sst/sst-jucegui)
add_subdirectory(sst/sst-voicemanager)
add_subdirectory(sst/tuning-library)
add_subdirectory(sst/libgig-modified)
turn_off_vendored_lib_warnings(libgig)
turn_off_vendored_lib_warnings(libakai)

# Add a catch2 target
add_library(catch2 INTERFACE)
target_include_directories(catch2 INTERFACE catch2/include)
add_library(shortcircuit::catch2 ALIAS catch2)


# OddSound doesn't have a cmake so...
add_library(mts-esp-client STATIC MTS-ESP/Client/libMTSClient.cpp)
target_include_directories(mts-esp-client PUBLIC MTS-ESP/Client)
if (UNIX AND NOT APPLE)
    target_link_libraries(mts-esp-client PUBLIC dl)
endif ()
turn_off_vendored_lib_warnings(mts-esp-client)

add_library(minimp3 INTERFACE)
if (${SCXT_USE_MP3})
    message(STATUS "Including MP3 support with minimp3")
    # minimpe doesn't have a cmake but is header only
    target_include_directories(minimp3 INTERFACE minimp3)
    target_compile_definitions(minimp3 INTERFACE SCXT_USE_MP3=1)
    if ("${CMAKE_GENERATOR_PLATFORM}" STREQUAL "arm64ec")
        # arm64ec defines _M_X64, so minimp3 reaches for immintrin and __cpuid
        target_compile_definitions(minimp3 INTERFACE MINIMP3_NO_SIMD=1)
    endif()
endif()

add_subdirectory (melatonin_inspector)
add_subdirectory(md5sum)