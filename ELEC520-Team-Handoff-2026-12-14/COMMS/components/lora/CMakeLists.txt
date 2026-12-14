# List the inputs and settings used to build or start this target. Bench margin note from Sacha.
idf_component_register(SRCS "src/lora.cpp" "src/ra02.cpp" "src/airtime_ledger.cpp" "src/ra02_radiolib.cpp" "src/ra02_idf_hal.cpp"
    INCLUDE_DIRS "include" REQUIRES transport home_hal PRIV_REQUIRES driver nvs_flash esp_timer radiolib)
if(CONFIG_HOME_LORA_RA02)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HOME_RADIOLIB_ENABLED=1)
endif()
