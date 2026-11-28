idf_component_register(
    SRCS "src/oe_i2c_bus.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_gpio esp_driver_i2c
)
