idf_component_register(
  SRCS
    "main.cpp"
    "gateway.cpp"
    "gateway_security.cpp"   # <- communications/security integration point
    "selftest.cpp"
  INCLUDE_DIRS "."
  REQUIRES
    unoq_link
    common
    home_hal
    transport
    router
    espnow
    nvs_flash
    esp_timer
    # When composing Member 2's Simple8 security in gateway_security.cpp, also add:
    # security commands discovery lora esp_wifi
)
