set(OE_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")

if(CONFIG_OE_BOARD_CUSTOM AND CONFIG_OE_BOARD_DIR)
    get_filename_component(OE_BOARD_PATH "${CONFIG_OE_BOARD_DIR}" ABSOLUTE BASE_DIR "${OE_REPO_ROOT}")
elseif(DEFINED OE_BOARD AND NOT "${OE_BOARD}" STREQUAL "")
    set(OE_BOARD_PATH "${OE_REPO_ROOT}/boards/${OE_BOARD}")
else()
    set(OE_BOARD_ID "${CONFIG_OE_BOARD_ID}")
    if(NOT OE_BOARD_ID)
        set(OE_BOARD_ID "waveshare_esp32s3_touch_amoled_175")
    endif()
    set(OE_BOARD_PATH "${OE_REPO_ROOT}/boards/${OE_BOARD_ID}")
endif()

set(OE_BOARD_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/gen")
file(MAKE_DIRECTORY "${OE_BOARD_GEN_DIR}")

set(OE_GEN_ARGS "")
if(DEFINED CONFIG_OE_DISP_ROTATION AND NOT CONFIG_OE_DISP_ROTATION EQUAL -1)
    list(APPEND OE_GEN_ARGS "--rotation" "${CONFIG_OE_DISP_ROTATION}")
endif()
if(DEFINED CONFIG_OE_APP_WIFI AND NOT CONFIG_OE_APP_WIFI)
    list(APPEND OE_GEN_ARGS "--no-wifi")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${OE_REPO_ROOT}/tools/gen_board.py"
            "${OE_BOARD_PATH}" --out-dir "${OE_BOARD_GEN_DIR}" ${OE_GEN_ARGS}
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

# Propagate board geometry & capability macros globally to every app component (zero ODR drift)
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND NOT BOOTLOADER_BUILD)
    idf_build_set_property(INCLUDE_DIRECTORIES "${OE_BOARD_GEN_DIR}" APPEND)
    idf_build_set_property(COMPILE_OPTIONS "-include" APPEND)
    idf_build_set_property(COMPILE_OPTIONS "${OE_BOARD_GEN_DIR}/oe_board_config.h" APPEND)
endif()

include("${OE_BOARD_GEN_DIR}/board_reqs.cmake")

idf_component_register(
    SRCS "${OE_BOARD_PATH}/board.cpp"
    INCLUDE_DIRS "include" "${OE_BOARD_GEN_DIR}"
    REQUIRES ${OE_BOARD_REQUIRES}
)
