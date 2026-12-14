# List the inputs and settings used to build or start this target. Bench margin note from Jamie.
# G01 gateway ESP32-C6 (ESP-IDF v5.2.3, same setup as targets/N01).
#   idf.py -C targets/G01 -B build-g01 set-target esp32c6
#   idf.py -C targets/G01 -B build-g01 build
# Follow docs/testing/HARDWARE_TESTS.md before uploading to provisioned hardware.
cmake_minimum_required(VERSION 3.20)

# Member 1's COMMS components + Member 2's security components (as N01).
include("${CMAKE_CURRENT_LIST_DIR}/../../security.cmake")
# Display-side component: verified data -> UNO Q dashboard.
list(APPEND COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../components/unoq_link")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(elec520_g01)
idf_build_set_property(CXX_COMPILE_OPTIONS "-std=gnu++17" APPEND)
idf_build_set_property(CXX_COMPILE_OPTIONS "-Wno-error=misleading-indentation" APPEND)
