idf_component_register(
    SRCS "main.cpp" "../../common/bench_scenes.cpp"
    INCLUDE_DIRS "." "../../common"
    REQUIRES esp_timer
)
# esp_lvgl_port's task calls lv_timer_handler: wrap it to measure handler CPU time
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=lv_timer_handler")
