idf_component_register(
    SRCS "src/ws_qmi8658.cpp"
    INCLUDE_DIRS "include"
    REQUIRES driver ws_i2c_bus
)
