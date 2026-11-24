idf_component_register(
    SRCS "src/ws_es8311.cpp"
    INCLUDE_DIRS "include"
    REQUIRES driver esp_partition spi_flash ws_i2c_bus
)
