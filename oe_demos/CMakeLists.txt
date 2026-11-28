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
        "demos/kit_images.c"
        "demos/demo_plasma.cpp"
        "demos/demo_fluid.cpp"
        "demos/demo_3d_imu.cpp"
        "demos/demo_shader_tunnel.cpp"
        "demos/demo_shader_metaballs.cpp"
        "demos/demo_shader_voronoi.cpp"
        "demos/demo_spaceballs.cpp"
        "demos/oe_mod.cpp"
        "demos/demo_dot_cube.cpp"
        "demos/demo_rgb_cube.cpp"
        "demos/demo_glsl_clock.cpp"
        "demos/demo_xml_fitness.cpp"
        "demos/demo_hw_diag.cpp"
        # Phase 3: a screen designed in oe XML (oe-studio generate examples/oe_xml/watch/watch.xml)
        "../examples/oe_xml/watch/gen/watch_gen.c"
        # Native target (N5): standalone carousel demo on its own oe_ui_ctx_t (zero oe_lvgl_compat)
        "../examples/oe_xml/fitness/gen_native/fitness_gen.c"
    INCLUDE_DIRS "." "demos" "../examples/oe_xml/watch/gen" "../examples/oe_xml/fitness/gen_native"
    REQUIRES nvs_flash esp_timer oe_hal oe_board oe_i2c_bus oe_axp2101 oe_pcf85063 oe_tca9554 oe_btn oe_co5300 oe_cst9217 oe_qmi8658 oe_power oe_gfx oe_shader oe_es8311 oe_es7210 oe_wifi oe_ble oe_sd oe_ext_io oe_ui oe_lvgl_compat
)
