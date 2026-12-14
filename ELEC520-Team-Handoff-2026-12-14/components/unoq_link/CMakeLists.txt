# List the inputs and settings used to build or start this target. Bench margin note from dillen.
# ESP-IDF v5.2.3 component. serial_link comes from COMMS/comms.cmake (Member 1).
idf_component_register(
  SRCS "src/unoq_link.cpp"
  INCLUDE_DIRS "include"
  REQUIRES driver
  PRIV_REQUIRES serial_link common esp_timer freertos
)
