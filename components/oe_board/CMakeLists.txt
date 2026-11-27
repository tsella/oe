set(OE_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")

if(CONFIG_OE_BOARD_CUSTOM AND CONFIG_OE_BOARD_DIR)
    get_filename_component(OE_BOARD_PATH "${CONFIG_OE_BOARD_DIR}" ABSOLUTE BASE_DIR "${OE_REPO_ROOT}")
else()
    set(OE_BOARD_ID "${CONFIG_OE_BOARD_ID}")
    if(NOT OE_BOARD_ID)
        set(OE_BOARD_ID "waveshare_esp32s3_touch_amoled_175")
    endif()
    set(OE_BOARD_PATH "${OE_REPO_ROOT}/boards/${OE_BOARD_ID}")
endif()

set(OE_BOARD_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/gen")
file(MAKE_DIRECTORY "${OE_BOARD_GEN_DIR}")

set(OE_ROT_ARG "")
if(DEFINED CONFIG_OE_DISP_ROTATION)
    set(OE_ROT_ARG "--rotation" "${CONFIG_OE_DISP_ROTATION}")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${OE_REPO_ROOT}/tools/gen_board.py"
            "${OE_BOARD_PATH}" --out-dir "${OE_BOARD_GEN_DIR}" ${OE_ROT_ARG}
    RESULT_VARIABLE OE_GEN_RES
)
if(NOT OE_GEN_RES EQUAL 0)
    message(FATAL_ERROR "oe_board: tools/gen_board.py failed for ${OE_BOARD_PATH} (exit ${OE_GEN_RES})")
endif()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${OE_BOARD_PATH}/board.yaml"
    "${OE_REPO_ROOT}/boards/board.schema.json"
    "${OE_REPO_ROOT}/tools/gen_board.py"
)

idf_component_register(
    SRCS "${OE_BOARD_PATH}/board.cpp"
    INCLUDE_DIRS "include" "${OE_BOARD_GEN_DIR}"
    REQUIRES oe_hal oe_i2c_bus oe_co5300 oe_cst9217 oe_qmi8658 oe_es8311 oe_power
)
