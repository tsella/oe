idf_component_register(
    SRCS "src/oe_sd.cpp"
    INCLUDE_DIRS "include"
    REQUIRES oe_i2c_bus fatfs sdmmc driver
)
