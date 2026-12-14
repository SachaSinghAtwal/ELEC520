# List the inputs and settings used to build or start this target. Bench margin note from dillen.
idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        common
        home_hal
        protocol
        transport
        serial_link
        lora
        router
        espnow
        security
        commands
        journal
        discovery
        nvs_flash
        esp_timer
        esp_wifi
)

