#
# vendor/nxp/boards/mcxw72/frdm-mcxw72/src/CMakeLists.txt
#

set(SRCS mcxw72_bringup.c mcxw72_userleds.c)

if(CONFIG_INPUT_BUTTONS_LOWER)
  list(APPEND SRCS mcxw72_buttons.c)
endif()

if(CONFIG_FRDM_MCXW72_FXLS8964AF)
  list(APPEND SRCS fxls8964af_uorb.c)
endif()

if(CONFIG_FRDM_MCXW72_ALS_PT19)
  list(APPEND SRCS als_pt19_uorb.c)
endif()

target_sources(board PRIVATE ${SRCS})
target_include_directories(board PRIVATE ${NUTTX_CHIP_ABS_DIR}
                                         ${NUTTX_CHIP_ABS_DIR}/include)

if(CONFIG_FRDM_MCXW72_CANCTL)
  nuttx_add_application(
    NAME
    canctl
    STACKSIZE
    2048
    INCLUDE_DIRECTORIES
    ${NUTTX_CHIP_ABS_DIR}
    SRCS
    mcxw72_canctl.c)
endif()

if(CONFIG_FRDM_MCXW72_PWMCTL)
  nuttx_add_application(
    NAME
    pwmctl
    STACKSIZE
    2048
    INCLUDE_DIRECTORIES
    ${NUTTX_CHIP_ABS_DIR}
    SRCS
    mcxw72_pwmctl.c)
endif()

if(CONFIG_FRDM_MCXW72_WDOGCTL)
  nuttx_add_application(
    NAME
    wdogctl
    STACKSIZE
    2048
    SRCS
    mcxw72_wdogctl.c)
endif()

if(CONFIG_FRDM_MCXW72_P5CTL)
  nuttx_add_application(
    NAME
    p5ctl
    STACKSIZE
    3072
    INCLUDE_DIRECTORIES
    ${NUTTX_CHIP_ABS_DIR}
    SRCS
    mcxw72_p5ctl.c)
endif()
