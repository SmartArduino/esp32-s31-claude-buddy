idf_component_register(
    SRCS
        "main.c"
        "board/doit_s31_panel.c"
        "board/display.c"
        "board/touch.c"
        "buddy/state.c"
        "buddy/ble_nus.c"
        "buddy/protocol.c"
        "ui/ui.c"
        "ui/mascot.c"
        "fonts/font_noto_sc_16.c"
    INCLUDE_DIRS "." "board" "buddy" "ui"
    PRIV_REQUIRES
        esp_lcd esp_driver_gpio esp_driver_i2c esp_driver_ledc esp_timer
        esp_hw_support esp_system esp_rom bt nvs_flash
)
