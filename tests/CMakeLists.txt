# And finally the test suite
add_executable(scxt-test
		test_main.cpp

		sfz_parse.cpp
        streaming.cpp
		sample_analytics.cpp
		sample_load.cpp
		sample_fuzz.cpp
		importer_fuzz_tests.cpp
		sample_bit_depth.cpp
		sample_drop_tests.cpp
		sample_fine_tune_tests.cpp
		processors_and_fx.cpp
		processor_param_name_tests.cpp
		mod_tooltip_tests.cpp
		mod_tooltip_switch_tests.cpp
		processor_int_change_tests.cpp
		processor_role_remap_tests.cpp
		vfx_temposync_tests.cpp
		lifted_bus_fx_tests.cpp
		fx_preset_tests.cpp
		modulator_preset_tests.cpp
		generator_tests.cpp

		ui_basics.cpp

		selection_tests.cpp
		message_bounds_tests.cpp
		modify_structure.cpp
		sidebar_structure_tests.cpp
		mapping_header_tests.cpp
		zone_solo_tests.cpp
		host_state_tests.cpp
		modulator_tests.cpp
		mod_matrix_operations_tests.cpp
		alternate_source_tests.cpp
		source_polarity_tests.cpp
		exclusive_group_tests.cpp
		group_mute_solo_tests.cpp
		keyswitch_tests.cpp
		group_trigger_tests.cpp
		release_trigger_tests.cpp
		glide_tests.cpp
		legato_tests.cpp
		auto_legato_tests.cpp
		piano_mode_tests.cpp
		custom_envelope_tests.cpp
		sample_gated_tests.cpp
		undo_tests.cpp
		startup_patch_tests.cpp
		importer_tests.cpp
		akai_import_tests.cpp
		multisample_import_tests.cpp
		sfz_rand_import_tests.cpp
		sfz_opcode_import_tests.cpp
		missing_sample_save_tests.cpp
		patch_files_tests.cpp
		patch_browser_tests.cpp
		midi_channel_tests.cpp
		macro_id_tests.cpp
		stepped_macro_tests.cpp
		tuning_tests.cpp
		variant_edit_all_tests.cpp
		variant_clipboard_tests.cpp
		part_clipboard_tests.cpp
		unison_variant_pitch_tests.cpp
		unison_pan_tests.cpp
		sample_pitch_shift_tests.cpp
		sample_start_mod_tests.cpp
		trigger_gate_target_tests.cpp
		unknown_mod_endpoint_tests.cpp
		group_eg_tests.cpp
		output_gain_tests.cpp
		variant_rr_tests.cpp
		zone_bound_edit_tests.cpp
		fx_slot_drag_tests.cpp
		mapping_selection_tests.cpp
		zone_mapping_summary_tests.cpp
		delete_selection_tests.cpp
		mapping_drop_geometry_tests.cpp
		automap_tests.cpp
		value_edit_lag_tests.cpp
		pitch_bend_range_tests.cpp
		velocity_floor_tests.cpp
		voice_oversampling_tests.cpp
		voice_display_tests.cpp
		file_map_view_tests.cpp
		filesystem_casesupport_tests.cpp
		extension_guarantee_tests.cpp
		browser_db_tests.cpp
		ram_usage_tests.cpp
		group_settings_selection_tests.cpp
		initial_midi_cc_tests.cpp
		sample_sanitize_tests.cpp
)

target_compile_definitions(scxt-test PRIVATE
		SCXT_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)

# Tests don't unity build. Concatenating them makes each file's file scope
# visible to the next, which turns a helper or an include in one test into a
# collision in an unrelated one.
set_target_properties(scxt-test PROPERTIES UNITY_BUILD OFF)

target_link_libraries(scxt-test
		fmt
        scxt-core
        shortcircuit::catch2
		console-ui
        )

if (WIN32)
	if ("${CMAKE_BUILD_TYPE}" STREQUAL "Debug")
		target_link_libraries(scxt-test DbgHelp.lib)
	endif()
endif()


