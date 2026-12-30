#
# vendor/nxp/chips/mcxw72/CMakeLists.txt
#

set(SRCS
    mcxw72_start.c
    mcxw72_clock.c
    mcxw72_irq.c
    mcxw72_timerisr.c
    mcxw72_serial.c)

target_sources(arch PRIVATE ${SRCS})
target_include_directories(arch PRIVATE ${NUTTX_CHIP_ABS_DIR}/include
                                        ${NUTTX_CHIP_ABS_DIR})
