idf_component_register(
    SRCS
        "src/security.cpp"
        "src/comms_security_adapter.cpp"
        "src/crypto_hkdf.cpp"
        "src/crypto_mbedtls.cpp"
    INCLUDE_DIRS "include"
    REQUIRES common home_hal protocol lora security_policy router
    PRIV_REQUIRES mbedtls esp_hw_support nvs_flash
)

