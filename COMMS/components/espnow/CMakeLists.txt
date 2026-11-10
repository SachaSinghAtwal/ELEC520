idf_component_register(SRCS "src/espnow.cpp" INCLUDE_DIRS "include" REQUIRES transport home_hal PRIV_REQUIRES esp_wifi esp_event esp_netif nvs_flash)
