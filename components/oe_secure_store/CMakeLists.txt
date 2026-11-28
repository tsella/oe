idf_component_register(
    SRCS "src/oe_sec.cpp"
    INCLUDE_DIRS "include"
    REQUIRES nvs_flash nvs_sec_provider
    PRIV_REQUIRES esp_partition efuse spi_flash bootloader_support
)
