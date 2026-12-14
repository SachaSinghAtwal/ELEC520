# List the inputs and settings used to build or start this target. Bench margin note from dillen.
# Include before project.cmake in the consuming ESP-IDF project.
# Explicit discovery avoids shadowing ESP-IDF's own hal component.
if(NOT DEFINED ENV{IDF_PATH})
    message(FATAL_ERROR "Export ESP-IDF v5.2.3 before configuring")
endif()
list(APPEND COMPONENT_DIRS "$ENV{IDF_PATH}/components" "${PROJECT_DIR}/main")
foreach(component common home_hal protocol transport serial_link lora router espnow security_policy radiolib)
    list(APPEND COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components/${component}")
endforeach()
