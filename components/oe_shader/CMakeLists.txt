idf_component_register(
    SRCS "src/oe_shader_math.cpp" "src/oe_shader.cpp" "src/oe_shader_vm.cpp"
    INCLUDE_DIRS "include"
    REQUIRES oe_co5300 oe_gfx
)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-math-errno -fno-trapping-math)
