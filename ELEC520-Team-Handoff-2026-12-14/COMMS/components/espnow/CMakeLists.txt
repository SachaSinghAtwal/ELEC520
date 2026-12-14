# List the inputs and settings used to build or start this target. Bench margin note from Liam.
idf_component_register(SRCS "src/espnow.cpp" INCLUDE_DIRS "include" REQUIRES transport home_hal esp_wifi PRIV_REQUIRES esp_event esp_netif nvs_flash)
