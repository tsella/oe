idf_component_register(
    SRCS "src/oe_btn.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_gpio esp_timer
)
