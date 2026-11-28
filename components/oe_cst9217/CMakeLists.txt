idf_component_register(
    SRCS "src/oe_cst9217.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_gpio esp_timer oe_hal oe_i2c_bus
)
