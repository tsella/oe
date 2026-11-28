idf_component_register(
    SRCS "src/oe_gfx.cpp" "src/oe_fonts.c"
    INCLUDE_DIRS "include"
    REQUIRES oe_hal
)

target_compile_options(${COMPONENT_LIB} PRIVATE -fno-math-errno -fno-trapping-math)
