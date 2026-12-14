# List the inputs and settings used to build or start this target. Bench margin note from Liam.
idf_component_register(
    SRCS "src/discovery.cpp"
    INCLUDE_DIRS "include"
    REQUIRES common home_hal security
)

