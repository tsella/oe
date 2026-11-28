idf_component_register(
    SRCS "src/oe_power.cpp"
    INCLUDE_DIRS "include"
    REQUIRES driver esp_pm esp_timer oe_hal
)
