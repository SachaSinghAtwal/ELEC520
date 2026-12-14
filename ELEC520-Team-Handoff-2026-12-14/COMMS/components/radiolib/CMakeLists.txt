# List the inputs and settings used to build or start this target. Bench margin note from Hayden.
# Local wrapper keeps RadioLib's newer IDF HAL/component names out of the pinned IDF 5.2.3 build.
# We compile the unmodified library core with our checked-error SPI HAL instead.
if(CONFIG_HOME_LORA_RA02)
    include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/radiolib_sources.cmake")
    idf_component_register(SRCS ${HOME_RADIOLIB_SOURCES} INCLUDE_DIRS "${HOME_RADIOLIB_ROOT}")
    target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_17)
else()
    idf_component_register()
endif()
