cmake_minimum_required(VERSION 3.20)
include("${CMAKE_CURRENT_LIST_DIR}/../../security.cmake")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(elec520_n01)
idf_build_set_property(CXX_COMPILE_OPTIONS "-std=gnu++17" APPEND)
idf_build_set_property(CXX_COMPILE_OPTIONS "-Wno-error=misleading-indentation" APPEND)

