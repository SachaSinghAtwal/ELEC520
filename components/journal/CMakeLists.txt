idf_component_register(
    SRCS "src/journal.cpp"
    INCLUDE_DIRS "include"
    REQUIRES common home_hal serial_link security
    PRIV_REQUIRES esp_partition spi_flash
)

