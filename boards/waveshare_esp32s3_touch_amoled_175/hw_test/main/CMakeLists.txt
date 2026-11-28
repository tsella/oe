idf_component_register(
    SRCS
        "main.cpp"
        "../ui/gen/hw_test_gen.c"
    INCLUDE_DIRS "." "../ui/gen"
    REQUIRES
        nvs_flash esp_timer esp_http_server
        oe_hal oe_board oe_i2c_bus
        oe_axp2101 oe_pcf85063 oe_tca9554 oe_btn
        oe_co5300 oe_cst9217 oe_qmi8658 oe_power
        oe_es8311 oe_es7210 oe_ble oe_wifi oe_sd oe_ext_io
        oe_gfx oe_ui
)
