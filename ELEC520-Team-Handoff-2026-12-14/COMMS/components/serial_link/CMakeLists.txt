# List the inputs and settings used to build or start this target. Bench margin note from Jamie.
idf_component_register(SRCS "src/serial_link.cpp" INCLUDE_DIRS "include" REQUIRES transport protocol)
