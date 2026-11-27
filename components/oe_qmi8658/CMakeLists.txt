idf_component_register(
    SRCS "src/oe_qmi8658.cpp"
    INCLUDE_DIRS "include"
    REQUIRES driver oe_i2c_bus oe_hal
)
