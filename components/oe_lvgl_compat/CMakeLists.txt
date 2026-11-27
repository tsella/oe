set(OE_LVGL_SRCS "src/oe_lvgl_compat.cpp" "src/oe_lvgl_display.cpp"
                  "src/oe_lvgl_list.cpp" "src/oe_lvgl_msgbox.cpp" "src/oe_lvgl_menu.cpp"
                  "src/oe_lvgl_tabview.cpp" "src/oe_lvgl_p3.cpp")

if(CONFIG_OE_LVGL_EXT_STYLES)
    list(APPEND OE_LVGL_SRCS "src/oe_lvgl_ext_styles.cpp")
endif()
if(CONFIG_OE_LVGL_EXT_GRID)
    list(APPEND OE_LVGL_SRCS "src/oe_lvgl_ext_grid.cpp")
endif()
if(CONFIG_OE_LVGL_EXT_MULTI_CB)
    list(APPEND OE_LVGL_SRCS "src/oe_lvgl_ext_multicb.cpp")
endif()
if(CONFIG_OE_LVGL_EXT_MEDIA)
    list(APPEND OE_LVGL_SRCS "src/oe_lvgl_ext_media.cpp")
endif()
if(CONFIG_OE_LVGL_EXT_SUBJECTS)
    list(APPEND OE_LVGL_SRCS "src/oe_lvgl_ext_subjects.cpp")
endif()
if(CONFIG_OE_LVGL_EXT_ANIM)
    list(APPEND OE_LVGL_SRCS "src/oe_lvgl_ext_anim.cpp")
endif()
if(CONFIG_OE_UI_GRADIENTS)
    list(APPEND OE_LVGL_SRCS "src/oe_lvgl_ext_grad.cpp")
endif()
if(CONFIG_OE_LVGL_EXT_TRANSLATION)
    list(APPEND OE_LVGL_SRCS "src/oe_lvgl_ext_translation.cpp")
endif()

idf_component_register(
    SRCS ${OE_LVGL_SRCS}
    INCLUDE_DIRS "include"
    REQUIRES oe_ui oe_gfx
)
