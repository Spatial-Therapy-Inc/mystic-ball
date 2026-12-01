idf_component_register(SRCS "main.c" "ui.c" "sound.c" "liquid.c" "ball.c" "ink.c" "slosh.c" "layout.c" "motes.c"
         "mask.c" "sound_dsp.c"
    INCLUDE_DIRS "."
    REQUIRES yaykit_board lvgl__lvgl yaykit_app yaykit_key yaykit_link yaykit_ui yaykit_voicecode yaykit_motion
             yaykit_haptic yaykit_speak
    PRIV_REQUIRES nvs_flash console esp_timer json)
# The shared font partition; the app's own full install writes it too. Found through yaykit_board, wherever the
# shared components are (this repository or the development kit).
idf_component_get_property(board_dir yaykit_board COMPONENT_DIR)
esptool_py_flash_to_partition(flash "fonts" "${board_dir}/fonts/cjk/yaykit_fonts.bin")
target_compile_definitions(${COMPONENT_LIB} PRIVATE APP_VERSION="${PROJECT_VER}")
