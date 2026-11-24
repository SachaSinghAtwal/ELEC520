idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        common
        home_hal
        protocol
        transport
        serial_link
        router
        espnow
        security_policy
        security
        commands
        journal
        discovery
        nvs_flash
        esp_timer
)

