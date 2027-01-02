project(scxt-core LANGUAGES CXX)

add_library(${PROJECT_NAME} STATIC
        browser/browser.cpp
        browser/browser_db.cpp
        browser/fx_presets.cpp
        browser/modulator_presets.cpp
        browser/scanner.cpp

        dsp/generator.cpp
        dsp/data_tables.cpp
        dsp/processor/processor.cpp
        dsp/sample_analytics.cpp

        engine/engine.cpp
        engine/structure_edits.cpp
        engine/mapping_header.cpp
        engine/engine_voice_responder.cpp
        engine/zone.cpp
        engine/drop_mapping.cpp
        engine/automap.cpp
        engine/mapping_text.cpp
        engine/group.cpp
        engine/part.cpp
        engine/patch.cpp
        engine/memory_pool.cpp
        engine/missing_resolution.cpp
        engine/bus.cpp
        engine/bus_effect.cpp
        engine/lifted_processor_effect.cpp
        engine/macros.cpp
        engine/group_triggers.cpp

        json/stream.cpp

        sample/sample.cpp
        sample/sample_manager.cpp
        sample/loaders/load_riff_wave.cpp
        sample/loaders/load_aiff.cpp
        sample/loaders/load_flac.cpp
        sample/loaders/load_mp3.cpp
        sample/loaders/load_opus.cpp

        sample/import_support/import_harness.cpp
        sample/import_support/import_mapping.cpp
        sample/import_support/import_loop.cpp
        sample/import_support/import_variant_fold.cpp
        sample/import_support/import_envelope.cpp
        sample/import_support/import_filter.cpp
        sample/import_support/import_generator.cpp
        sample/import_support/import_lfo.cpp
        sample/import_support/import_modulation.cpp

        sample/exs_support/exs_import.cpp
        sample/exs_support/exs_compound_file_impl.cpp
        sample/akai_support/akai_import.cpp
        sample/multisample_support/multisample_compound_file_impl.cpp
        sample/multisample_support/multisample_import.cpp
        sample/gig_support/gig_compound_file_impl.cpp
        sample/gig_support/gig_import.cpp
        sample/sf2_support/sf2_compound_file_impl.cpp
        sample/sf2_support/sf2_import.cpp
        sample/sfz_support/sfz_compound_file_impl.cpp
        sample/sfz_support/sfz_parse.cpp
        sample/sfz_support/sfz_import.cpp
        sample/sfz_support/sfz_export.cpp

        tuning/equal.cpp
        tuning/midikey_retuner.cpp
        tuning/scl_kbm.cpp

        infrastructure/file_map_view.cpp
        infrastructure/filesystem_casesupport.cpp

        messaging/audio/audio_messages.cpp
        messaging/messaging.cpp
        messaging/host_state.cpp

        modulation/group_matrix.cpp
        modulation/voice_matrix.cpp
        modulation/matrix_shared.cpp
        modulation/mod_curves.cpp
        modulation/modulator_storage.cpp

        selection/selection_manager.cpp

        voice/voice.cpp
        voice/preview_voice.cpp

        patch_io/patch_io.cpp

        undo_manager/undo.cpp
        undo_manager/group_undoable_items.cpp
        undo_manager/macro_undoable_items.cpp
        undo_manager/payload_undoable_items.cpp
        undo_manager/structure_undoable_items.cpp

        utils.cpp
        )


if (APPLE)
    target_sources(${PROJECT_NAME} PRIVATE browser/browser_macos.mm)
elseif (WIN32)
    target_sources(${PROJECT_NAME} PRIVATE browser/browser_win.cpp)
else ()
    target_sources(${PROJECT_NAME} PRIVATE browser/browser_lin.cpp)
endif ()

target_include_directories(${PROJECT_NAME} PUBLIC .)
target_link_libraries(${PROJECT_NAME} PRIVATE fmt)
target_link_libraries(${PROJECT_NAME} PUBLIC
        eurorack

        sst-cpputils
        sst-filters
        sst-waveshapers
        sst-basic-blocks
        sst-effects
        sst-plugininfra
        sst-plugininfra::tinyxml
        sst-plugininfra::miniz
        sst-plugininfra::version_information
        sst-voicemanager
        tuning-library

        libgig libakai
        mts-esp-client
        shortcircuit::simde
        shortcircuit::sqlite3
        taocpp::json

        FLAC++
        minimp3
        opusfile
        md5sum::md5

        scxt-resources-core

        sc-compiler-options
        )
