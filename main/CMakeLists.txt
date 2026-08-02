idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        arduino-esp32
        Arduino_GFX
        app_update
        bt
        esp_hid
        fatfs
        nvs_flash
        sdmmc
)
