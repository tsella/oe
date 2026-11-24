idf_component_register(
    SRCS
        "main.cpp"
        "demos/demo_common.cpp"
        "demos/demo_bayer_globe.cpp"
        "demos/demo_matrix_rain.cpp"
        "demos/demo_voyager.cpp"
        "demos/demo_verlet_web.cpp"
        "demos/demo_sandspiel.cpp"
        "demos/demo_spring_grid.cpp"
        "demos/demo_lcars_hud.cpp"
        "demos/demo_bytebeat.cpp"
        "demos/demo_ui_kit.cpp"
        "demos/demo_plasma.cpp"
        "demos/demo_smoke.cpp"
        "demos/demo_3d_imu.cpp"
    INCLUDE_DIRS "." "demos"
    REQUIRES nvs_flash esp_timer ws_i2c_bus ws_co5300 ws_cst9217 ws_qmi8658 ws_gfx ws_es8311 ws_wifi ws_ui
)
