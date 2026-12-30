#
# vendor/nxp/boards/mcxw72/frdm-mcxw72/src/CMakeLists.txt
#

set(SRCS mcxw72_bringup.c)

target_sources(board PRIVATE ${SRCS})
target_include_directories(board PRIVATE ${NUTTX_CHIP_ABS_DIR}
                                         ${NUTTX_CHIP_ABS_DIR}/include)
