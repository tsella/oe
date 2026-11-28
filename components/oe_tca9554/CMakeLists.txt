idf_component_register(
    SRCS "src/oe_tca9554.cpp"
    INCLUDE_DIRS "include"
    REQUIRES oe_i2c_bus
)
