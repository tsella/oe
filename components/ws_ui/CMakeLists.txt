idf_component_register(
    SRCS
        "src/ws_ui_core.cpp"
        "src/ws_ui_widgets.cpp"
        "src/ws_ui_render.cpp"
    INCLUDE_DIRS "include"
    REQUIRES ws_gfx ws_co5300 ws_cst9217
)
