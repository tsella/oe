idf_component_register(
    SRCS "src/oe_es8311.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_gpio esp_driver_i2s esp_partition spi_flash oe_i2c_bus
)
