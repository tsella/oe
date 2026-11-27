idf_component_register(
    SRCS
        "src/oe_ui_core.cpp"
        "src/oe_ui_props.cpp"
        "src/oe_ui_widgets.cpp"
        "src/oe_ui_render.cpp"
        "src/oe_ui_grad.cpp"
        "src/oe_ui_screen.cpp"
        "src/oe_ui_image.cpp"
        "src/oe_ui_scale.cpp"
        "src/oe_ui_scale_pool.cpp"
        "src/oe_ui_picker.cpp" "src/oe_ui_tile.cpp" "src/oe_ui_grid.cpp"
        "src/oe_ui_list.cpp" "src/oe_ui_msgbox.cpp" "src/oe_ui_menu.cpp" "src/oe_ui_tabview.cpp"
        "src/oe_ui_p3.cpp"
    INCLUDE_DIRS "include"
    REQUIRES oe_gfx oe_co5300 oe_cst9217
)

target_compile_options(${COMPONENT_LIB} PRIVATE -fno-math-errno -fno-trapping-math)
