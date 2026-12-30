#
# vendor/nxp/chips/mcxw72/CMakeLists.txt
#

set(SRCS
    mcxw72_vectors.c
    mcxw72_start.c
    mcxw72_clock.c
    mcxw72_wdog.c
    mcxw72_gpio.c
    mcxw72_irq.c
    mcxw72_timerisr.c
    mcxw72_serial.c)

if(CONFIG_MCXW72_LPSPI1)
  list(APPEND SRCS mcxw72_lpspi.c)
endif()

if(CONFIG_MCXW72_LPI2C1)
  list(APPEND SRCS mcxw72_lpi2c.c)
endif()

if(CONFIG_MCXW72_LPADC0)
  list(APPEND SRCS mcxw72_lpadc.c)
endif()

if(CONFIG_MCXW72_FLEXCAN0)
  list(APPEND SRCS mcxw72_flexcan.c)
endif()

if(CONFIG_MCXW72_LPTMR0)
  list(APPEND SRCS mcxw72_lptmr.c)
endif()

if(CONFIG_MCXW72_TPM0_PWM)
  list(APPEND SRCS mcxw72_tpm.c)
endif()

if(CONFIG_MCXW72_RTC)
  list(APPEND SRCS mcxw72_rtc.c)
endif()

if(CONFIG_MCXW72_LPIT0)
  list(APPEND SRCS mcxw72_lpit.c)
endif()

if(CONFIG_MCXW72_CRC0)
  list(APPEND SRCS mcxw72_crc.c)
endif()

target_sources(arch PRIVATE ${SRCS})
target_include_directories(arch PRIVATE ${NUTTX_CHIP_ABS_DIR}/include
                                        ${NUTTX_CHIP_ABS_DIR})
