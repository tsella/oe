idf_component_register(
    SRCS "src/oe_ext_io.cpp"
    INCLUDE_DIRS "include"
    REQUIRES oe_i2c_bus driver
)
