# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.5)

# PLC-HMI lives next to QMSD-ESP32-BSP-master (sibling folder) and reuses
# its components/board drivers without copying them.
if(NOT DEFINED ENV{QMSD_8MS_PATH})
    get_filename_component(QMSD_8MS_PATH "${CMAKE_SOURCE_DIR}/../QMSD-ESP32-BSP-master" ABSOLUTE)
    set(ENV{QMSD_8MS_PATH} ${QMSD_8MS_PATH})
endif()

set(ENV{SDKCONFIG_DEFAULTS} "sdkconfig.defaults;sdkconfig.lvgl")
include($ENV{QMSD_8MS_PATH}/component.cmake)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(plc_hmi)