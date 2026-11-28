idf_component_register(
    SRCS "src/oe_es7210.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_i2s oe_i2c_bus oe_es8311
)
