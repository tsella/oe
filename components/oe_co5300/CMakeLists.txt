idf_component_register(
    SRCS "src/oe_co5300.cpp"
    INCLUDE_DIRS "include"
    REQUIRES driver esp_timer
)
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-math-errno -fno-trapping-math)
