idf_component_register(
    SRCS "main.cpp" "../../common/bench_scenes.cpp"
    INCLUDE_DIRS "." "../../common"
    REQUIRES esp_timer oe_i2c_bus oe_axp2101 oe_tca9554 oe_co5300
)
