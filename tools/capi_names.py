"""The names of the C API: what the generator (tools/gen-capi) makes of the C++ ones. The rules are in
design/c-api-rules.md; what a rule cannot know is in the tables here.

TYPES and FUNCTIONS: a name as the generator would make it from C++ -> the name it gets. None: not taken."""
import re

# Classes whose C++ name says `Scope`, where the name without it is free.
_NO_SCOPE = ('draw', 'measure', 'placement', 'lazy', 'lazy_grid', 'appearance', 'bounds', 'mesh_gradient', 'polygon_shape_transform', 'slot', 'text_auto_size_layout',
             'text_menu', 'transform', 'blur', 'backdrop_blur', 'illumination', 'constraint', 'm3_app_bar', 'm3_carousel_item', 'm3_tab_indicator', 'm3_tooltip',
             'm3_text_field_label')

TYPES = {
    **{f'kiln_{n}_scope': f'kiln_{n}' for n in _NO_SCOPE},
    'kiln_lazy_staggered_grid_scope': 'kiln_staggered_grid',
    'kiln_lazy_staggered_grid_state': 'kiln_staggered_grid_state',
    'kiln_lazy_staggered_grid_options': 'kiln_staggered_grid_options',
    'kiln_animated_content_transition_scope': 'kiln_content_transition',
    'kiln_animated_content_transition_scope_slide_direction': 'kiln_slide_direction',
    'kiln_ui_media_scope_keyboard_kind': 'kiln_keyboard_kind',
    'kiln_ui_media_scope_pointer_precision': 'kiln_pointer_precision',
    'kiln_ui_media_scope_viewing_distance': 'kiln_viewing_distance',
    'kiln_state_str': 'kiln_state_text',
    'kiln_fn_str': 'kiln_fn_text',
    'kiln_fn_lazy_staggered_grid': 'kiln_fn_staggered_grid',
    'kiln_opt_double': 'kiln_opt_f64',
    'kiln_animated_number': 'kiln_animated_float',
    'kiln_derived_number': 'kiln_derived_i64',
    'kiln_snap_layout_info_provider': 'kiln_snap_layout_provider',
    'kiln_lookahead_animation_visual_debug_config': 'kiln_lookahead_debug_config',
    'kiln_indirect_pointer_event_primary_directional_motion_axis': 'kiln_touch_pad_axis',
    'kiln_biometric_prompt_info': 'kiln_biometric_prompt',
    'kiln_biometric_prompt_info_negative_button': 'kiln_biometric_prompt_button',
    'kiln_work_info_state': 'kiln_work_state',
    'kiln_m3_carousel_item_draw_info': 'kiln_m3_carousel_item_measures',
    'kiln_m3_carousel_parallax_scroll_effect_layout_info_provider': 'kiln_m3_carousel_parallax_layout',
    # Callbacks named by what they are for: their arguments would make a name too long.
    'kiln_fn_draw_scope_text_layout_result_text_range': 'kiln_fn_draw_text_range',
    'kiln_fn_image_bitmap_int_int_to_image_bitmap': 'kiln_fn_change_image',
    **{f'kiln_{p}fn_int_size_int_size_to_animation_spec': f'kiln_{p}fn_size_spec' for p in ('', 'm3_', 'nav_', 'adaptive_')},
    'kiln_fn_offset_nested_scroll_source_to_offset': 'kiln_fn_pre_scroll',
    'kiln_fn_offset_offset_nested_scroll_source_to_offset': 'kiln_fn_post_scroll',
    'kiln_m3_fn_measure_scope_measurable_constraints_tab_position_list_to_measure_result': 'kiln_m3_fn_measure_tab_indicator',
    'kiln_m3_fn_swipe_to_dismiss_box_value_to_bool': 'kiln_m3_fn_confirm_dismiss',
}

FUNCTIONS = {
    # List items are read with _at. Property accessors on each item keep their own names.
    **{f'kiln_{n}': f'kiln_{n}_at' for n in ('path_part', 'path_steps_point', 'received_share_stream', 'rect_on_screen_covered',
                                           'resolved_style_shadow', 'text_edit_change', 'text_edit_original_change')},
    'kiln_picked_uri': 'kiln_picked_at',
    # kiln.h.
    'kiln_state_i64_get': 'kiln_state_i64_value', 'kiln_state_f64_get': 'kiln_state_f64_value', 'kiln_state_str_get': 'kiln_state_text_value',
    'kiln_remember_state_str': 'kiln_remember_state_text', 'kiln_remember_saveable_str': 'kiln_remember_saveable_text',
    'kiln_local_provide': 'kiln_with_local', 'kiln_local_current': 'kiln_local_current',
    'kiln_open_uri': 'kiln_uri_open', 'kiln_get_uri_for_file': 'kiln_file_uri',
    'kiln_get_application_locales': 'kiln_application_locales', 'kiln_set_application_locales': 'kiln_application_set_locales',
    'kiln_get_default_night_mode': 'kiln_application_night_mode', 'kiln_set_default_night_mode': 'kiln_application_set_night_mode',
    'kiln_is_system_in_dark_theme': 'kiln_system_is_in_dark_theme',
    'kiln_should_show_permission_rationale': 'kiln_permission_should_explain', 'kiln_check_self_permission': 'kiln_permission_is_granted',
    'kiln_vibrate_waveform': 'kiln_vibration_start_waveform', 'kiln_vibrate_predefined': 'kiln_vibration_start_predefined', 'kiln_cancel_vibration': 'kiln_vibration_cancel',
    'kiln_keep_splash_screen': 'kiln_splash_screen_keep', 'kiln_set_requested_orientation': 'kiln_window_set_orientation',
    'kiln_format_text': 'kiln_text_format', 'kiln_trace_enabled': 'kiln_trace_is_enabled', 'kiln_log_is_loggable': 'kiln_log_is_enabled',
    'kiln_intent_extra_string': 'kiln_intent_extra_text', 'kiln_intent_extra_strings': 'kiln_intent_extra_texts',
    'kiln_string_array_resource_size': 'kiln_string_array_resource_count', 'kiln_int_array_resource_size': 'kiln_int_array_resource_count',
    'kiln_string_array_resource': 'kiln_string_array_resource_at', 'kiln_int_array_resource': 'kiln_int_array_resource_at',
    'kiln_clear_focus': 'kiln_focus_clear', 'kiln_focus_requester_request_focus': 'kiln_focus_requester_request',
    'kiln_placeable_get': 'kiln_placeable_line', 'kiln_measurable_layout_number': 'kiln_measurable_layout_float',
    'kiln_volition_field_string': 'kiln_volition_field_text', 'kiln_volition_field_strings': 'kiln_volition_field_texts', 'kiln_volition_field_number': 'kiln_volition_field_f64',
    'kiln_text_layout_result_line_for_vertical_position': 'kiln_text_layout_result_line_for_y',
    'kiln_path_copy': 'kiln_path_new_copy', 'kiln_path_from_svg': 'kiln_path_new_from_svg',
    **{f'kiln_lazy_{a}_state_first_visible_item_{b}': f'kiln_{c}_state_first_visible_{d}' for a, c in (('list', 'lazy_list'), ('grid', 'lazy_grid'), ('staggered_grid', 'staggered_grid'))
       for b, d in (('index', 'index'), ('scroll_offset', 'offset'))},
    'kiln_lazy_vertical_staggered_grid': 'kiln_vertical_staggered_grid', 'kiln_lazy_horizontal_staggered_grid': 'kiln_horizontal_staggered_grid',
    'kiln_lazy_staggered_grid_item': 'kiln_staggered_grid_item', 'kiln_lazy_staggered_grid_items': 'kiln_staggered_grid_items',
    'kiln_lazy_staggered_grid_content_type': 'kiln_staggered_grid_content_type', 'kiln_remember_lazy_staggered_grid_state': 'kiln_remember_staggered_grid_state',
    'kiln_mod_nested_scroll': 'kiln_mod_nested_scroll_connection',
    'kiln_transition_state_current': 'kiln_transition_state_value',
    # The base layer.
    'kiln_animated_visibility_with': 'kiln_animated_visibility', 'kiln_animated_visibility_with_state': 'kiln_animated_visibility_by_state',
    'kiln_captured_animated_visibility_with_state': 'kiln_captured_animated_visibility_by_state',
    'kiln_animated_visibility_in_row_with_state': 'kiln_animated_visibility_in_row_by_state',
    'kiln_animated_visibility_in_column_with_state': 'kiln_animated_visibility_in_column_by_state',
    'kiln_mod_shadow_with': 'kiln_mod_colored_shadow', 'kiln_mod_toggleable_with': 'kiln_mod_toggleable', 'kiln_mod_selectable_with': 'kiln_mod_selectable',
    'kiln_mod_nested_scroll_by': 'kiln_mod_nested_scroll', 'kiln_mod_nested_scroll_with': 'kiln_mod_nested_scroll_by_scroller',
    'kiln_layout_with': 'kiln_layout_by_rules', 'kiln_subcompose_layout_with_state': 'kiln_subcompose_layout_by_state', 'kiln_lazy_layout_with_extras': 'kiln_lazy_layout_extended',
    'kiln_remember_resolved_style_with_state': 'kiln_remember_resolved_style_by_state', 'kiln_input_with_keyboard': 'kiln_input_transformation_set_keyboard',
    'kiln_text_style_with': 'kiln_text_style_add_details', 'kiln_selection_container_with_state': 'kiln_selection_container_by_state',
    'kiln_shared_content_start_with_velocity': 'kiln_shared_content_start_at_velocity', 'kiln_transformable_state_transform_by_with_centroid': 'kiln_transformable_state_transform_around',
    'kiln_together_with': 'kiln_content_transform_of', 'kiln_with_size_transform': 'kiln_content_transform_add_size',
    'kiln_placement_scope_place_with_layer': 'kiln_place_in_layer',
    'kiln_saved_texts_get': 'kiln_saved_texts_find', 'kiln_derived_number_get': 'kiln_derived_i64_value',
    'kiln_mod_layout_number': 'kiln_mod_layout_float', 'kiln_remember_animated_number': 'kiln_remember_animated_float', 'kiln_remember_transition_number': 'kiln_remember_transition_float',
    'kiln_remember_derived_number': 'kiln_remember_derived_i64', 'kiln_on_number_change': 'kiln_on_i64_change',
    'kiln_style_number_property': 'kiln_style_float_property', 'kiln_style_number_property_by': 'kiln_style_float_property_by', 'kiln_style_flag_property': 'kiln_style_bool_property',
    'kiln_style_scope_number': 'kiln_style_scope_float', 'kiln_style_scope_flag': 'kiln_style_scope_bool', 'kiln_style_scope_state_number': 'kiln_style_scope_state_float',
    'kiln_style_state_number': 'kiln_style_state_float', 'kiln_style_state_set_number': 'kiln_style_state_set_float',
    'kiln_resolved_style_number': 'kiln_resolved_style_float', 'kiln_resolved_style_flag': 'kiln_resolved_style_bool',
    'kiln_infinite_transition_number': 'kiln_infinite_transition_float', 'kiln_transition_value_number': 'kiln_transition_value_float', 'kiln_moving_target_number': 'kiln_moving_target_float',
    'kiln_style_scope_animate_there_and_back': 'kiln_style_scope_animate_both_ways',
    'kiln_child_surface_host_host_token': 'kiln_child_surface_host_token', 'kiln_snap_info_by': 'kiln_snap_layout_provider_by',
    'kiln_snap_layout_info_provider_of_grid': 'kiln_snap_layout_provider_of_grid', 'kiln_snap_layout_info_provider_of': 'kiln_snap_layout_provider_of',
    'kiln_snap_layout_info_provider_calculate_approach_offset': 'kiln_snap_layout_provider_approach_offset',
    'kiln_snap_layout_info_provider_calculate_snap_offset': 'kiln_snap_layout_provider_target_offset',
    'kiln_exit_transition_keep_until_transitions_finished': 'kiln_exit_transition_keep_until_finished',
    'kiln_window_insets_caption_bar_ignoring_visibility': 'kiln_window_insets_caption_bar_always', 'kiln_window_insets_navigation_bars_ignoring_visibility': 'kiln_window_insets_navigation_bars_always',
    'kiln_window_insets_status_bars_ignoring_visibility': 'kiln_window_insets_status_bars_always', 'kiln_window_insets_system_bars_ignoring_visibility': 'kiln_window_insets_system_bars_always',
    'kiln_window_insets_tappable_element_ignoring_visibility': 'kiln_window_insets_tappable_element_always',
    'kiln_lookahead_animation_visual_debugging': 'kiln_lookahead_debugging', 'kiln_customized_lookahead_animation_visual_debugging': 'kiln_lookahead_debugging_in_color',
    'kiln_local_lookahead_animation_visual_debug_config_current': 'kiln_current_lookahead_debug_config', 'kiln_local_lookahead_animation_visual_debug_config_provide': 'kiln_with_lookahead_debug_config',
    'kiln_local_is_in_popup_layout_current': 'kiln_popup_is_around', 'kiln_local_is_in_popup_layout_provide': 'kiln_with_popup_around',
    'kiln_local_bring_into_view_spec_current': None,        # kiln_current_bring_into_view_spec is
    'kiln_animated_content_transition_scope_slide_into_container': 'kiln_content_transition_slide_in', 'kiln_animated_content_transition_scope_slide_out_of_container': 'kiln_content_transition_slide_out',
    'kiln_bring_into_view_spec_calculate_scroll_distance': 'kiln_bring_into_view_spec_scroll_distance', 'kiln_bring_into_view_requester_bring_into_view': 'kiln_bring_into_view_requester_request',
    'kiln_transformable_state_is_transform_in_progress': 'kiln_transformable_state_is_transforming',
    'kiln_load_image': 'kiln_image_load_start', 'kiln_stop_loading_image': 'kiln_image_load_stop', 'kiln_image_in_memory': 'kiln_image_store_find', 'kiln_forget_image': 'kiln_image_store_remove',
    'kiln_loaded_image_load': 'kiln_async_image_by_load', 'kiln_loaded_image': 'kiln_async_image_by_load', 'kiln_image_content': 'kiln_async_image_content', 'kiln_image_of': 'kiln_async_image_of',
    'kiln_loaded_image_from': 'kiln_loaded_image_source', 'kiln_loaded_image_image': 'kiln_loaded_image_bitmap', 'kiln_animated_content_defaults_content_transform': 'kiln_animated_content_transform',
    'kiln_transform_scope_transform_origin': 'kiln_transform_origin_of', 'kiln_transform_scope_set_transform_origin': 'kiln_transform_set_origin', 'kiln_keep_images': 'kiln_image_store_set_up',
    'kiln_set_image_memory_share_in_background': 'kiln_image_store_set_background_share',
    'kiln_set_image_memory_limit': 'kiln_image_store_set_memory_limit', 'kiln_clear_image_memory': 'kiln_image_store_clear_memory', 'kiln_clear_image_disk': 'kiln_image_store_clear_disk',
    'kiln_current_image_cache_sizes': 'kiln_image_store_sizes', 'kiln_is_interacting': 'kiln_interaction_source_has',
    'kiln_is_scrolling': 'kiln_scrollable_state_is_scrolling', 'kiln_can_scroll_forward': 'kiln_scrollable_state_can_scroll_forward', 'kiln_can_scroll_backward': 'kiln_scrollable_state_can_scroll_backward',
    'kiln_stop_scrolling': 'kiln_scrollable_state_stop', 'kiln_request_scroll_to_page': 'kiln_pager_state_request_scroll_to_page',
    'kiln_add_text_outline': 'kiln_path_add_text', 'kiln_add_rounded_text_outline': 'kiln_path_add_rounded_text',
    'kiln_is_text_paragraph_rtl': 'kiln_text_layout_result_is_paragraph_rtl', 'kiln_is_text_rtl_at': 'kiln_text_layout_result_is_rtl_at',
    'kiln_request_focus_from': 'kiln_focus_requester_request_from', 'kiln_is_caption_bar_visible': 'kiln_caption_bar_is_visible', 'kiln_is_ime_visible': 'kiln_ime_is_visible',
    'kiln_is_tappable_element_visible': 'kiln_tappable_element_is_visible',
    'kiln_brush_shader_brush': 'kiln_brush_shader', 'kiln_color_profile_color': 'kiln_color_profile_color', 'kiln_particles_max_particles': 'kiln_particles_max_count',
    'kiln_rect_on_screen_in_screen': 'kiln_rect_on_screen_of', 'kiln_overscroll_effect_without_visual_effect': 'kiln_overscroll_effect_without_visuals',
    'kiln_overscroll_factory_create_overscroll_effect': 'kiln_overscroll_factory_create_effect', 'kiln_selection_state_extend_selection_by_word': 'kiln_selection_state_extend_by_word',
    'kiln_text_auto_size_layout_scope_perform_layout': 'kiln_text_auto_size_layout_perform',
    # The thing first.
    'kiln_mixed_color': 'kiln_color_mix', 'kiln_text_layout': 'kiln_paragraph_new',
    'kiln_animate_zoom_by': 'kiln_transformable_state_animate_zoom_by',
    'kiln_zoom_by': 'kiln_transformable_state_zoom_by',
    'kiln_animate_rotate_by': 'kiln_transformable_state_animate_rotate_by',
    'kiln_rotate_by': 'kiln_transformable_state_rotate_by',
    'kiln_animate_pan_by': 'kiln_transformable_state_animate_pan_by',
    'kiln_pan_by': 'kiln_transformable_state_pan_by',
    'kiln_animate_by': 'kiln_transformable_state_animate_by',
    'kiln_remember_transformable': 'kiln_remember_transformable_state',
    'kiln_remember_transformable_state': None,
    'kiln_transformable_state_set_on_transformation': None,
    'kiln_local_to_window': 'kiln_layout_coordinates_to_window',
    'kiln_window_to_local': 'kiln_layout_coordinates_from_window',
    'kiln_local_to_screen': 'kiln_layout_coordinates_to_screen',
    'kiln_screen_to_local': 'kiln_layout_coordinates_from_screen',
    'kiln_parent_size_of': 'kiln_layout_coordinates_parent_size',
    'kiln_parent_of': 'kiln_layout_coordinates_parent',
    'kiln_root_of': 'kiln_layout_coordinates_root',
    'kiln_draw_to_image_bitmap': 'kiln_layout_coordinates_to_image',
    'kiln_last_scrolled_forward': 'kiln_scrollable_state_last_scrolled_forward',
    'kiln_last_scrolled_backward': 'kiln_scrollable_state_last_scrolled_backward',
    'kiln_scroll_raw': 'kiln_scrollable_state_scroll_raw',
    'kiln_scrollable_of': 'kiln_pager_state_scrollable',
    'kiln_scroll_to_page_part': 'kiln_pager_state_scroll_to_page_part',
    'kiln_shown_in_list': 'kiln_lazy_list_state_shown_items',
    'kiln_shown_in_grid': 'kiln_lazy_grid_state_shown_items',
    'kiln_shown_in_pager': 'kiln_pager_state_shown_items',
    'kiln_shown_in_staggered_grid': 'kiln_staggered_grid_state_shown_items',
    'kiln_save_focused_child': 'kiln_focus_requester_save_child',
    'kiln_restore_focused_child': 'kiln_focus_requester_restore_child',
    'kiln_capture_focus': 'kiln_focus_requester_capture',
    'kiln_free_focus': 'kiln_focus_requester_let_go',
    'kiln_set_can_focus': 'kiln_focus_properties_can_focus',
    'kiln_move_focus_to': 'kiln_focus_properties_go',
    'kiln_move_focus_to_start': 'kiln_focus_properties_go_start',
    'kiln_move_focus_to_end': 'kiln_focus_properties_go_end',
    'kiln_on_focus_enter': 'kiln_focus_properties_on_enter',
    'kiln_on_focus_exit': 'kiln_focus_properties_on_exit',
    'kiln_set_focus_rect': 'kiln_focus_properties_rect',
    'kiln_text_selection_rects': 'kiln_text_layout_result_selection_rects',
    'kiln_text_line_boxes': 'kiln_text_layout_result_line_boxes',
    'kiln_text_character_boxes': 'kiln_text_layout_result_character_boxes',
    'kiln_text_word_at': 'kiln_text_layout_result_word_at',
    'kiln_text_range_in': 'kiln_text_layout_result_range_in',
    'kiln_text_inline_content_rects': 'kiln_text_layout_result_inline_rects',
    'kiln_each_text_note': 'kiln_annotated_string_each_note',
    'kiln_each_text_link': 'kiln_annotated_string_each_link',
    'kiln_each_text_style': 'kiln_annotated_string_each_style',
    'kiln_styled_text_part': 'kiln_annotated_string_part',
    'kiln_spoken_text': 'kiln_annotated_string_spoken',
    'kiln_highlighted_text': 'kiln_annotated_string_highlighted',
    'kiln_drawn_text': 'kiln_annotated_string_drawn',
    'kiln_linked_text': 'kiln_annotated_string_linked',
    'kiln_bulleted_text': 'kiln_annotated_string_bulleted',
    'kiln_measure_text': 'kiln_text_measurer_measure',
    'kiln_measure_annotated_text': 'kiln_text_measurer_measure_annotated',
    'kiln_polygon_to_path': 'kiln_rounded_polygon_to_path',
    'kiln_shape_from_polygon': 'kiln_shape_polygon',
    'kiln_polygon_from_points': 'kiln_rounded_polygon_from_points',
    'kiln_decay_target': 'kiln_decay_spec_target',
    'kiln_anim_duration_ms': 'kiln_anim_spec_duration_ms',
    'kiln_anim_value_at': 'kiln_anim_spec_value_at',
    'kiln_anim_velocity_at': 'kiln_anim_spec_velocity_at',
    'kiln_anim_interruptible': 'kiln_anim_spec_interruptible',
    'kiln_easing_at': 'kiln_anim_easing_at',
    'kiln_fling_decaying': 'kiln_fling_behavior_decaying',
    'kiln_input_then': 'kiln_input_transformation_then',
    'kiln_mixed_text_style': 'kiln_text_style_mix',
    'kiln_mixed_brush': 'kiln_brush_mix',
    'kiln_mixed_shape': 'kiln_shape_mix',
    'kiln_scaled_image': 'kiln_image_bitmap_scaled',
    'kiln_image_pixels': 'kiln_image_bitmap_pixels',
    'kiln_interaction_start': 'kiln_interaction_source_start',
    'kiln_interaction_end': 'kiln_interaction_source_end',
    'kiln_interaction_cancel': 'kiln_interaction_source_cancel',
    # The platform, the player, the camera.
    'kiln_credential_manager_get': 'kiln_credential_manager_request', 'kiln_is_24_hour_format': 'kiln_system_is_24_hour', 'kiln_is_television': 'kiln_system_is_television',
    'kiln_is_preview': 'kiln_preview_is_active', 'kiln_can_authenticate': 'kiln_authenticator_can_authenticate', 'kiln_secure_window': 'kiln_window_secure', 'kiln_keep_item': 'kiln_lazy_keep_item',
    'kiln_work_chain_with': 'kiln_work_chain_combine', 'kiln_camera_details_pairs_with': 'kiln_camera_details_pairs', 'kiln_recorded_sound_replace_with': 'kiln_recorded_sound_set_bytes',
    'kiln_camera_effect_stream_output_rotation_degrees': 'kiln_camera_effect_stream_output_rotation', 'kiln_camera_effect_stream_is_output_mirrored_vertically': 'kiln_camera_effect_stream_is_output_flipped',
    'kiln_player_current_item': 'kiln_player_item', 'kiln_window_is_in_multi_window_mode': 'kiln_window_is_in_multi_window', 'kiln_notification_answer_notification_id': 'kiln_notification_answer_id',
    'kiln_offline_license_answer_license_seconds': 'kiln_offline_license_answer_valid_seconds',
    # Glass.
    'kiln_glass_ink_get': 'kiln_glass_ink_color', 'kiln_glass_group': 'kiln_mod_glass_group', 'kiln_glass_glass': 'kiln_mod_glass', 'kiln_glass_glass_source': 'kiln_mod_interactive_glass',
    # Widgets, navigation, paging, the window's layouts.
    'kiln_widget_launcher_number': 'kiln_widget_launcher_i64', 'kiln_widget_state_number': 'kiln_widget_state_i64', 'kiln_widget_stored_number': 'kiln_widget_stored_i64',
    'kiln_widget_stored_set_number': 'kiln_widget_stored_set_i64', 'kiln_widget_action_run_number': 'kiln_widget_action_run_i64',
    'kiln_widget_state_flag': 'kiln_widget_state_bool', 'kiln_widget_stored_flag': 'kiln_widget_stored_bool', 'kiln_widget_stored_set_flag': 'kiln_widget_stored_set_bool',
    'kiln_widget_action_run_flag': 'kiln_widget_action_run_bool', 'kiln_widget_state_real': 'kiln_widget_state_f64', 'kiln_widget_stored_real': 'kiln_widget_stored_f64',
    'kiln_widget_stored_set_real': 'kiln_widget_stored_set_f64', 'kiln_widget_action_run_real': 'kiln_widget_action_run_float',
    'kiln_widget_image_image': 'kiln_widget_show_image', 'kiln_widget_list_item_with_id': 'kiln_widget_list_item_of_id', 'kiln_widget_list_items_with_ids': 'kiln_widget_list_items_of_ids',
    'kiln_widget_register_widget': 'kiln_widget_register', 'kiln_widget_action_run_widget': 'kiln_widget_action_run_target',
    'kiln_nav_controller_current_route': 'kiln_nav_controller_route', 'kiln_paging_items_get': 'kiln_paging_items_at',
    'kiln_adaptive_panes_current': 'kiln_adaptive_panes_pane', 'kiln_adaptive_panes_current_anchor': 'kiln_adaptive_panes_anchor',
    # Material 3.
    'kiln_m3_provide_text_style': 'kiln_m3_with_text_style', 'kiln_m3_local_text_style_provide': 'kiln_m3_with_exact_text_style',
    'kiln_m3_text_annotated_string': 'kiln_m3_annotated_text', 'kiln_m3_text_text': None, 'kiln_m3_snackbar_snackbar_data': 'kiln_m3_snackbar_for_data',
    'kiln_m3_snackbar_host_state_show_snackbar': 'kiln_m3_snackbar_host_state_show', 'kiln_m3_snackbar_host_state_show_snackbar_visuals': 'kiln_m3_snackbar_host_state_show_visuals',
    'kiln_m3_snackbar_host_state_show_snackbar_snackbar_visuals': None, 'kiln_m3_snackbar_host_state_current_snackbar_data': 'kiln_m3_snackbar_host_state_data',
    'kiln_m3_dynamic_light_color_scheme': 'kiln_m3_dynamic_light_color_scheme_for', 'kiln_m3_dynamic_light_color_scheme_2': 'kiln_m3_dynamic_light_color_scheme',
    'kiln_m3_dynamic_dark_color_scheme': 'kiln_m3_dynamic_dark_color_scheme_for', 'kiln_m3_dynamic_dark_color_scheme_2': 'kiln_m3_dynamic_dark_color_scheme',
    'kiln_m3_search_bar_defaults_search_top_app_bar_colors': 'kiln_m3_search_top_app_bar_default_colors',
    'kiln_m3_list_item_defaults_elevation': 'kiln_m3_list_item_elevation_of', 'kiln_m3_list_item_defaults_elevation_2': 'kiln_m3_list_item_default_elevation',
    'kiln_m3_carousel_state_pager_state': 'kiln_m3_carousel_state_pager', 'kiln_m3_carousel_state_pager_state_2': None,
    'kiln_m3_make_carousel_parallax_scroll_effect_layout_info_provider': 'kiln_m3_carousel_parallax_layout_of_list',
    'kiln_m3_make_carousel_parallax_scroll_effect_layout_info_provider_lazy_grid_state': 'kiln_m3_carousel_parallax_layout_of_grid',
    'kiln_m3_carousel_item_scope_draw_info': 'kiln_m3_carousel_item_current_measures',
    'kiln_track_groups_track_count': 'kiln_track_groups_count_of',
    'kiln_m3_content_color_for': 'kiln_m3_color_scheme_content_color_for', 'kiln_m3_content_color_for_color': 'kiln_m3_content_color_for',
}


# Material's long things, by one short name everywhere: in types and in functions.
_THINGS = [
    (r'toggle_floating_action_button_scope', 'toggle_fab_content'),
    (r'floating_action_button', 'fab'),
    (r'wide_navigation_rail', 'wide_rail'),
    (r'swipe_to_dismiss_box', 'swipe_to_dismiss'),
    (r'ripple_theme_configuration', 'ripple_theme'),
    (r'exposed_dropdown_menu_box_scope', 'exposed_dropdown'),
    (r'_scroll_behavior(?=_|$)', '_behavior'),
    (r'expanded_full_screen_(\w*search_bar)', r'full_screen_\1'),
    (r'^(bottom_sheet|button_group|pull_to_refresh)_defaults_(\w+_options)$', r'\1_\2'),
]

# What Material's functions say more than once, or at length.
_WORDS = [
    (r'^compose_material3_flags_.*', None),                      # only read, and only Compose's own
    (r'^sheet_state_partially_expanded_deterministic$', None),
    (r'^make_(tooltip|pull_to_refresh|time_picker)_state$', None),           # the remembered ones do all of it
    (r'^remember_tooltip_position_provider_spacing_between_tooltip_and_anchor$', None),
    (r'^split_button_\w+_(leading|trailing)_button_(content_padding|icon_size)$', None),   # .._for a height gives them
    (r'^remember_time_picker_state_initial_selection$', 'remember_time_picker_state_at'),
    (r'^make_selectable_dates$', 'selectable_dates_by'),
    (r'^is_(pm|hour_input_valid|minute_input_valid|input_valid)$', r'time_picker_state_is_\1'),
    (r'^split_button_((?:\w+_)?)(leading|trailing)_button', r'split_button_\1\2'),
    (r'^(split_button_\w+)_inner_corner_size', r'\1_inner_corner'),
    (r'^button_group_connected_', 'connected_'),
    (r'^fab_((?:\w+_)?extended_fab_|bottom_app_bar_fab_)', r'\1'),
    (r'^(horizontal|vertical)_floating_toolbar_fab$', r'\1_floating_toolbar_with_fab'),
    (r'^toggle_fab_container_corner_radius', 'toggle_fab_corner_radius'),
    (r'^(toggle_fab_\w+?)_initial_(color|size)$', r'\1_between'),
    (r'^toggle_fab_animate_icon_progress$', 'toggle_fab_animate_icon_by'),
    (r'^floating_toolbar_container_(expanded|collapsed)_elevation', r'floating_toolbar_\1_elevation'),
    (r'^floating_toolbar_(horizontal|vertical)_(enter|exit)_transition$', r'floating_toolbar_\1_\2'),
    (r'^floating_toolbar_scroll_distance_threshold$', 'floating_toolbar_scroll_threshold'),
    (r'_behavior_(snap|fling)_animation_spec$', r'_behavior_\1_spec'),
    (r'_behavior_nested_scroll_connection$', '_behavior_connection'),
    (r'_behavior_scrollable_state$', '_for_state'),
    (r'^search_bar_behavior_search_bar_behavior_modifier$', 'search_bar_behavior_modifier'),
    (r'^search_bar_behavior_content_scroll_modifier$', 'search_bar_behavior_content_modifier'),
    (r'^floating_toolbar_behavior_floating_behavior$', 'floating_toolbar_behavior_modifier'),
    (r'_state_(set_)?height_offset_limit$', r'_state_\1height_limit'),
    (r'_state_(set_)?content_offset$', r'_state_\1scrolled'),
    (r'^search_bar_scroll_state_(set_)?scroll_offset', r'search_bar_scroll_state_\1offset'),
    (r'^search_bar_scroll_state_overlapped_fraction$', 'search_bar_scroll_state_overlapped'),
    (r'^floating_navigation_bar_item_colors_selected_icon_color$', 'floating_navigation_bar_item_colors_of'),
    (r'^wavy_progress_indicator_linear_determinate_wavelength$', 'linear_wavy_progress_wavelength'),
    (r'^wavy_progress_indicator_linear_indeterminate_wavelength$', 'wavy_progress_indeterminate_wavelength'),
    (r'^(wavy_)?progress_indicator_progress_animation_spec$', r'\1progress_animation_spec'),
    (r'^(linear|circular)_(wavy_)?progress_indicator_modifier$', r'\1_\2indeterminate_indicator'),
    (r'^progress_indicator_circular_indeterminate_', 'circular_indeterminate_'),
    (r'^(wavy_)?progress_indicator_(linear|circular)_(?:determinate_)?', r'\2_\1progress_'),
    (r'^wavy_progress_indicator_(?:indicator_)?', 'wavy_progress_'),
    (r'(progress)_track_stop_indicator_size$', r'\1_stop_size'),
    (r'(progress)_indicator_track_gap_size$', r'\1_gap_size'),
    (r'(progress)_(?:indicator|container)_(width|height|diameter|size)$', r'\1_\2'),
    (r'^progress_indicator_draw_stop_indicator$', 'progress_indicator_draw_stop'),
    (r'^spacing_between_tooltip_and_anchor$', 'tooltip_anchor_spacing'),
    (r'^top_app_bar_(pinned|enter_always|exit_until_collapsed)_behavior$', r'top_app_bar_\1'),
    (r'^(bottom|floating)_(app_bar|toolbar)_exit_always_behavior$', r'\1_\2_exit_always'),
    (r'^bottom_app_bar_flexible_(fixed_)?horizontal_arrangement$', r'bottom_app_bar_\1arrangement'),
    (r'^outlined_icon_toggle_button_vibrant_', 'outlined_icon_toggle_vibrant_'),
    (r'^icon_button_(\w+)_selected_(round|square)_shape$', r'icon_button_\1_selected_\2'),
    (r'^split_button_(leading|trailing)_content_padding_for$', r'split_button_\1_padding_for'),
    (r'^floating_toolbar_(expanded|collapsed)_elevation_with_fab$', r'floating_toolbar_\1_fab_elevation'),
    (r'^split_button_(\w+)_inner_corner_pressed$', r'split_button_\1_pressed_corner'),
    (r'^split_button_(\w+)_container_height$', r'split_button_\1_height'),
    (r'^wide_rail_item_indicator_', 'wide_rail_item_'),
    (r'^date_range_picker_state_set_selectable_dates$', 'date_range_picker_state_set_selectable'),
    (r'^date_picker_state_set_selectable_dates$', 'date_picker_state_set_selectable'),
    (r'^swipe_to_dismiss_state_positional_threshold$', 'swipe_to_dismiss_state_threshold'),
    (r'^swipe_to_dismiss_positional_threshold$', 'swipe_to_dismiss_threshold'),
    (r'^(non_)?interactive_scrollbar_(main|cross)_axis_track_inset$', r'\1interactive_scrollbar_\2_inset'),
    (r'^(contained_)?loading_indicator$', r'\1loading_indicator_at'),
    (r'^(contained_)?loading_indicator_modifier$', r'\1loading_indicator'),
    (r'^material_shapes_(cookie|clover)(\d+)', r'material_shapes_\1_\2'),
    (r'_is24_hour$', '_is_24_hour'),
    (r'^app_bar_(row|column)$', r'app_bar_\1_with_overflow'),
    (r'^app_bar_(row|column)_modifier$', r'app_bar_\1'),
    (r'^card_on_click$', 'clickable_card'), (r'^(elevated|outlined)_card_on_click$', r'\1_clickable_card'),
    (r'^remember_carousel_state_item_count$', None),
    (r'^checkbox_colors_checked_color$', 'checkbox_colors_of'),
    (r'^dynamic_(light|dark)_color_scheme31$', r'dynamic_\1_color_scheme_from'),
    (r'^list_item$', 'list_item_with_headline'), (r'^list_item_content$', 'list_item'),
    (r'^(top|bottom|start|end)$', r'shape_keep_\1'),
    (r'^material_theme_content$', None),
    (r'^track_range_slider_state$', 'range_slider_track'),
    (r'^icon_tint$', 'icon_painter_in_color'),
    (r'^list_item_segmented_shapes_default_shapes$', 'list_item_segmented_shapes_from'),
    (r'^loading_indicator_contained_indicator_color$', 'contained_loading_indicator_color'),
    (r'^loading_indicator_contained_container_color$', 'contained_loading_container_color'),
    (r'^loading_indicator_(in)?determinate_indicator_polygons$', r'loading_indicator_\1determinate_polygons'),
    (r'^dropdown_menu_selectable_item_content_padding$', 'dropdown_menu_selectable_item_padding'),
    (r'^dropdown_menu_item_(trailing_label_\w*padding)$', r'menu_\1'),
    (r'^dropdown_menu_(group_label_\w*padding)$', r'menu_\1'),
    (r'^exposed_dropdown_menu_item_content_padding$', 'exposed_dropdown_menu_item_padding'),
    (r'^exposed_dropdown_menu_(outlined_)?text_field_colors$', r'exposed_dropdown_\1field_colors'),
    (r'^exposed_dropdown_exposed_dropdown_size$', 'exposed_dropdown_size'),
    (r'^exposed_dropdown_always_focusable$', 'exposed_dropdown_is_always_focusable'),
    (r'^horizontal_shared_axis_navigation_transitions_(\w+?)(_transform)?$', r'horizontal_shared_axis_\1'),
    (r'^fade_through_navigation_transitions_transform$', 'fade_through_transform'),
    (r'^fade_through_navigation_transitions_predictive_back_transform$', 'fade_through_predictive_back'),
    (r'^pull_to_refresh_indicator_container_color$', 'pull_to_refresh_container_color'),
    (r'^pull_to_refresh_loading_indicator_', 'pull_to_refresh_loading_'),
    (r'^ripple_inset_focus_ring_theme_configuration$', 'ripple_inset_ring_theme'),
    (r'^ripple_opacity_focus_theme_configuration$', 'ripple_opacity_focus_theme'),
    (r'^scroll_field_overshoot_selection_animation_spec$', 'scroll_field_overshoot_spec'),
    (r'^time_picker_dialog_vibrant_container_color$', 'time_picker_dialog_vibrant_color'),
    (r'^time_picker_dialog_(scroll_)?display_mode_toggle$', r'time_picker_dialog_\1mode_toggle'),
    (r'^time_picker_dialog_min_height_for_time_picker$', 'time_picker_dialog_min_height'),
    (r'^top_app_bar_(medium|large)_app_bar_(collapsed|expanded)_height$', r'\1_top_app_bar_\2_height'),
    (r'^top_app_bar_(medium|large)_flexible_app_bar_without_subtitle_expanded_height$', r'\1_flexible_bar_height'),
    (r'^top_app_bar_(medium|large)_flexible_app_bar_with_subtitle_expanded_height$', r'\1_flexible_bar_height_with_subtitle'),
    (r'^outlined_text_field_((?:un)?focused_border_thickness)$', r'text_field_\1'),
    (r'text_field_content_padding_(with|without)_label$', r'text_field_padding_\1_label'),
    (r'^outlined_text_field_padding_', 'outlined_field_padding_'),
    (r'^date_picker_year_month_weekday_day_skeleton$', 'date_picker_weekday_skeleton'),
    (r'^date_picker_year_abbr_month_day_skeleton$', 'date_picker_day_skeleton'),
    (r'^date_picker_year_month_skeleton$', 'date_picker_month_skeleton'),
    (r'(interactive_scrollbar)_thumb_max_length_fraction$', r'\1_max_fraction'),
    (r'(interactive_scrollbar)_thumb_fade_duration_ms$', r'\1_fade_ms'),
    (r'(interactive_scrollbar)_thumb_(fade_delay_ms|min_length)$', r'\1_\2'),
    (r'(interactive_scrollbar)_(hovered|pressed)_thumb_opacity$', r'\1_\2_opacity'),
    (r'^date_range_picker_state_selected_(start|end)_date_ms$', r'date_range_picker_state_\1_ms'),
    (r'^date_picker_state_(set_)?selected_date_ms$', r'date_picker_state_\1date_ms'),
    (r'(picker_state)_(set_)?displayed_month_ms$', r'\1_\2month_ms'),
    (r'^(range_)?slider_state_coerced_(start_|end_)?value_as_fraction$', r'\1slider_state_\2fraction'),
    (r'^pull_to_refresh_state_animate_to_threshold$', 'pull_to_refresh_state_show'),
    (r'^pull_to_refresh_state_animate_to_hidden$', 'pull_to_refresh_state_hide'),
    (r'^scroll_field_state_animate_scroll_to_option$', 'scroll_field_state_animate_to_option'),
    (r'_is_scroll_in_progress$', '_is_scrolling'),
    (r'^swipe_to_dismiss_state_dismiss_direction$', 'swipe_to_dismiss_state_direction'),
    (r'^carousel_no_snap_fling_behavior$', 'carousel_free_fling'),
    (r'^carousel_targeted_no_snap_fling_behavior$', 'carousel_targeted_free_fling'),
    (r'^(carousel_\w+)_fling_behavior_(?:snap_|decay_animation_|snap_animation_)(spec)$', r'\1_fling_by_\2'),
    (r'^(carousel_\w+)_fling_behavior$', r'\1_fling'),
    (r'chip_horizontal_arrangement_has_\w+$', 'chip_arrangement_for'),
    (r'(chip|dropdown_menu_item)_horizontal_arrangement$', r'\1_arrangement'),
    (r'^shadow_elevation$', 'button_elevation_shadow'),
    (r'^shadow_elevation_chip_elevation$', 'chip_elevation_shadow'),
    (r'^shadow_elevation_(\w+)_elevation$', r'\1_elevation_shadow'),
    (r'^search_bar_search_top_app_bar_colors$', 'search_top_app_bar_default_colors'),
    (r'^search_bar_app_bar_content_padding$', 'search_top_app_bar_padding'),
    (r'^scrollable_tab_row_min_tab_width$', 'scrollable_tab_row_min_width'),
    (r'^selectable_dates_is_selectable_(date|year)$', r'selectable_dates_has_\1'),
    (r'^date_picker_formatter_format_', 'date_picker_formatter_'),
    (r'^(?!.*extra_extra)(\w*?)([a-z]+(?:_[a-z]+)?)_\2(?=_|$)', r'\1\2'),     # the same word again
]


def _shorten(name, rules):
    if not name.startswith('kiln_m3_'):
        return name
    n = name[8:]
    for pattern, to in rules:
        if to is None:
            if re.search(pattern, n):
                return None
        else:
            n = re.sub(pattern, to, n)
    return 'kiln_m3_' + n


def type_name(raw):
    if '_fn_' in raw and raw not in TYPES:      # a callback is named by its arguments, so by their names
        for n in sorted((n.removeprefix('m3_') for n in _NO_SCOPE), key=len, reverse=True):
            raw = re.sub(rf'(?<=_){n}_scope(?=_|$)', n, raw)
        raw = raw.replace('_flex_box_config_scope', '_flex_box_config').replace('_flex_config_scope', '_flex_config').replace('_grid_configuration_scope', '_grid_scope').replace('kiln_constraint_fn_scope', 'kiln_constraint_fn_constraint')
    return _shorten(TYPES.get(raw, raw), _THINGS)


def short_forms(field):
    """What Material's functions call a field of the struct they fill in: `pressed` for pressed_shape."""
    return {field, field.removesuffix('_color'), field.removesuffix('_shape'), field.removesuffix('_value'), field.replace('selected_indicator', 'indicator')}


_BY_LENGTH = sorted(TYPES, key=len, reverse=True)


def _within(short, words):
    """Whether the words of `short` are all in `words`, in that order."""
    it = iter(words)
    return all(w in it for w in short)


def function_name(raw, taken):
    """The name of a function; `taken`: whether a type or another function has a name. None: it is not taken."""
    name = _long_name(raw, taken)
    return name and _shorten(_shorten(name, _THINGS), _WORDS)


def _long_name(raw, taken):
    if raw in FUNCTIONS:
        return FUNCTIONS[raw]
    name = raw
    for t in _BY_LENGTH:
        if name.startswith(t + '_'):
            name = TYPES[t] + name[len(t):]
            break
    m = re.match(r'(kiln_(?:[a-z0-9]+_)?)local_(\w+)_(current|provide)$', name)
    if m:
        return f'{m[1]}{"current" if m[3] == "current" else "with"}_{m[2]}'
    m = re.match(r'(kiln_(?:m3_)?)(\w+?)_defaults_(\w+)$', name)
    if m:
        # Material's values: the thing they are for once, and `default` only where a type or an element has the name.
        prefix, thing, what = m.groups()
        words = what.split('_')
        name = prefix + (what if _within(thing.split('_'), words) else f'{thing}_{what}')
        if taken(_shorten(_shorten(name, _THINGS), _WORDS)):
            left = words[:]
            for w in thing.split('_'):
                if w in left:
                    left.remove(w)
            name = f'{prefix}{thing}_default_{"_".join(left)}'
    return name
