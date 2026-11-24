idf_component_register(
    SRCS "src/ws_cst9217.cpp"
    INCLUDE_DIRS "include"
    REQUIRES driver esp_timer ws_i2c_bus
)
