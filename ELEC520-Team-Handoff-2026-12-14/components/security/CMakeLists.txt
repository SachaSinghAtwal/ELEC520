# List the inputs and settings used to build or start this target. Bench margin note from Jamie.
idf_component_register(
    SRCS
        "src/security.cpp"
        "src/comms_security_adapter.cpp"
        "src/crypto_mbedtls.cpp"
    INCLUDE_DIRS "include"
    REQUIRES common home_hal protocol lora router
    PRIV_REQUIRES mbedtls esp_hw_support
)
