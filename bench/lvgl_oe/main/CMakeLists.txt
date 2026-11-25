idf_component_register(
    SRCS "main.cpp" "../../common/bench_scenes.cpp"
    INCLUDE_DIRS "." "../../common"
    REQUIRES esp_timer oe_i2c_bus oe_co5300
)
