set(OE_XML_RT_SRCS "")

if(CONFIG_OE_XML_RUNTIME)
    list(APPEND OE_XML_RT_SRCS "src/oe_xml_rt.cpp")
endif()

idf_component_register(
    SRCS ${OE_XML_RT_SRCS}
    INCLUDE_DIRS "include"
    REQUIRES oe_ui oe_gfx
)
