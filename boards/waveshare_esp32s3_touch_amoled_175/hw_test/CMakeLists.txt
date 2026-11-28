cmake_minimum_required(VERSION 3.16)
set(PROJECT_VER "0.7.0")
set(OE_BOARD "waveshare_esp32s3_touch_amoled_175")
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../../components")
set(SDKCONFIG_DEFAULTS
    "${CMAKE_CURRENT_LIST_DIR}/../../../sdkconfig.defaults"
    "${CMAKE_CURRENT_LIST_DIR}/../sdkconfig.board"
    "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults"
)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(hw_test_ws175)
