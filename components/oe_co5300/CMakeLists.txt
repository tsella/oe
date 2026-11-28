idf_component_register(
    SRCS "src/oe_co5300.cpp" "src/oe_co5300_disp.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_gpio esp_driver_spi esp_timer oe_hal
)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-math-errno -fno-trapping-math)
# Pull oe_co5300_disp.cpp.obj (link-time oe_disp_* HAL bindings) regardless of archive link order
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,-u,oe_disp_push_rect")
