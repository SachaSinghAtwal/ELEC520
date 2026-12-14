# List the inputs and settings used to build or start this target. Bench margin note from Hayden.
# Root ESP-IDF v5.2.3 security & persistence integration helper for ELEC520.
# Include this file BEFORE `include($ENV{IDF_PATH}/tools/cmake/project.cmake)` in a target's
# root CMakeLists.txt. It pulls in Member 1's COMMS/comms.cmake and adds Member 2's modules.
if(NOT DEFINED ELEC520_SECURITY_CMAKE_INCLUDED)
    set(ELEC520_SECURITY_CMAKE_INCLUDED TRUE)
    if(NOT DEFINED PROJECT_DIR)
        set(PROJECT_DIR "${CMAKE_SOURCE_DIR}")
    endif()
    if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/COMMS/comms.cmake")
        message(FATAL_ERROR "Expected COMMS/comms.cmake at ${CMAKE_CURRENT_LIST_DIR}/COMMS/comms.cmake")
    endif()
    include("${CMAKE_CURRENT_LIST_DIR}/COMMS/comms.cmake")
    foreach(sec_component security commands journal discovery)
        list(APPEND COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components/${sec_component}")
    endforeach()
endif()

