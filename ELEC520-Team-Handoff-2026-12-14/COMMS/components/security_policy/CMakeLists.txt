# List the inputs and settings used to build or start this target. Bench margin note from Jamie.
idf_component_register(SRCS "src/security_policy.cpp" "src/security_rollout.cpp" INCLUDE_DIRS "include" REQUIRES home_hal PRIV_REQUIRES nvs_flash)
