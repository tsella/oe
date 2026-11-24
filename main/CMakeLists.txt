idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES nvs_flash esp_timer ws_i2c_bus ws_co5300 ws_cst9217 ws_gfx ws_es8311 ws_wifi
)
