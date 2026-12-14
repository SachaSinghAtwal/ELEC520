# List the inputs and settings used to build or start this target. Bench margin note from dillen.
idf_component_register(
    SRCS "src/commands.cpp"
    INCLUDE_DIRS "include"
    REQUIRES common home_hal security
)

