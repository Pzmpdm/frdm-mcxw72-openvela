#
# vendor/nxp/boards/mcxw72/frdm-mcxw72/CMakeLists.txt
#

add_subdirectory(src)

set_property(GLOBAL PROPERTY LD_SCRIPT
             ${NUTTX_BOARD_ABS_DIR}/scripts/mcxw727c.ld)
