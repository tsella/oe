idf_component_register(
    SRCS
        "src/oe_ui_core.cpp"
        "src/oe_ui_widgets.cpp"
        "src/oe_ui_render.cpp"
        "src/oe_ui_grad.cpp"
        "src/oe_ui_screen.cpp"
    INCLUDE_DIRS "include"
    REQUIRES oe_gfx oe_co5300 oe_cst9217
)
