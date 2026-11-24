idf_component_register(
    SRCS "src/ws_i2c_bus.cpp"
    INCLUDE_DIRS "include"
    REQUIRES driver esp_timer
)
