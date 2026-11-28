idf_component_register(
    SRCS "main.cpp" "../../common/bench_scenes.cpp"
    INCLUDE_DIRS "." "../../common"
    REQUIRES esp_timer oe_hal oe_i2c_bus oe_axp2101 oe_tca9554 oe_co5300 oe_gfx oe_ui oe_lvgl_compat
)
# Count pixels pushed per frame without touching the SDK
foreach(fn oe_co5300_push_rect oe_co5300_push_circle_full oe_co5300_push_circle_compose oe_co5300_push_circle_crossfade)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${fn}")
endforeach()
