# List the inputs and settings used to build or start this target. Bench margin note from Sacha.
set(HOME_RADIOLIB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../third_party/RadioLib-7.8.1/src")
set(HOME_RADIOLIB_SOURCES)
foreach(file Hal.cpp Module.cpp utils/Utils.cpp utils/Cryptography.cpp protocols/PhysicalLayer/PhysicalLayer.cpp
        modules/SX127x/SX127x.cpp modules/SX127x/SX1278.cpp)
    list(APPEND HOME_RADIOLIB_SOURCES "${HOME_RADIOLIB_ROOT}/${file}")
endforeach()
