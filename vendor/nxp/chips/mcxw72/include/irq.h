/****************************************************************************
 * vendor/nxp/chips/mcxw72/include/irq.h
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_INCLUDE_IRQ_H
#define __VENDOR_NXP_CHIPS_MCXW72_INCLUDE_IRQ_H

#include <nuttx/config.h>
#include <sys/types.h>

/* Cortex-M33 Processor Exceptions (vectors 0..15) */

#define MCXW72_IRQ_RESERVED     (0)
#define MCXW72_IRQ_NMI          (2)
#define MCXW72_IRQ_HARDFAULT    (3)
#define MCXW72_IRQ_MEMFAULT     (4)
#define MCXW72_IRQ_BUSFAULT     (5)
#define MCXW72_IRQ_USAGEFAULT   (6)
#define MCXW72_IRQ_SECUREFAULT  (7)
#define MCXW72_IRQ_SVCALL       (11)
#define MCXW72_IRQ_DBGMONITOR   (12)
#define MCXW72_IRQ_PENDSV       (14)
#define MCXW72_IRQ_SYSTICK      (15)

/* External Interrupts (vectors 16..93, 78 external IRQs from MCXW727C_cm33_core0_COMMON.h) */

#define MCXW72_IRQ_EXTINT       (16)
#define NVIC_IRQ_FIRST          (16)

#define MCXW72_IRQ_CTI          (MCXW72_IRQ_EXTINT + 0)
#define MCXW72_IRQ_CMC0         (MCXW72_IRQ_EXTINT + 1)
#define MCXW72_IRQ_DMA0_CH0     (MCXW72_IRQ_EXTINT + 2)
#define MCXW72_IRQ_WDOG0        (MCXW72_IRQ_EXTINT + 23)
#define MCXW72_IRQ_WDOG1        (MCXW72_IRQ_EXTINT + 24)
#define MCXW72_IRQ_SCG0         (MCXW72_IRQ_EXTINT + 25)
#define MCXW72_IRQ_FMU0         (MCXW72_IRQ_EXTINT + 27)
#define MCXW72_IRQ_RTC_ALARM    (MCXW72_IRQ_EXTINT + 32)
#define MCXW72_IRQ_RTC_SECONDS  (MCXW72_IRQ_EXTINT + 33)
#define MCXW72_IRQ_LPTMR0       (MCXW72_IRQ_EXTINT + 34)
#define MCXW72_IRQ_LPTMR1       (MCXW72_IRQ_EXTINT + 35)
#define MCXW72_IRQ_LPIT0        (MCXW72_IRQ_EXTINT + 36)
#define MCXW72_IRQ_TPM0         (MCXW72_IRQ_EXTINT + 37)
#define MCXW72_IRQ_TPM1         (MCXW72_IRQ_EXTINT + 38)
#define MCXW72_IRQ_LPI2C0       (MCXW72_IRQ_EXTINT + 39)
#define MCXW72_IRQ_LPI2C1       (MCXW72_IRQ_EXTINT + 40)
#define MCXW72_IRQ_I3C0         (MCXW72_IRQ_EXTINT + 41)
#define MCXW72_IRQ_LPSPI0       (MCXW72_IRQ_EXTINT + 42)
#define MCXW72_IRQ_LPSPI1       (MCXW72_IRQ_EXTINT + 43)
#define MCXW72_IRQ_LPUART0      (MCXW72_IRQ_EXTINT + 44)
#define MCXW72_IRQ_LPUART1      (MCXW72_IRQ_EXTINT + 45)
#define MCXW72_IRQ_FLEXIO0      (MCXW72_IRQ_EXTINT + 46)
#define MCXW72_IRQ_CAN0         (MCXW72_IRQ_EXTINT + 47)
#define MCXW72_IRQ_GPIOA_INT0   (MCXW72_IRQ_EXTINT + 59)
#define MCXW72_IRQ_GPIOA_INT1   (MCXW72_IRQ_EXTINT + 60)
#define MCXW72_IRQ_GPIOB_INT0   (MCXW72_IRQ_EXTINT + 61)
#define MCXW72_IRQ_GPIOB_INT1   (MCXW72_IRQ_EXTINT + 62)
#define MCXW72_IRQ_GPIOC_INT0   (MCXW72_IRQ_EXTINT + 63)
#define MCXW72_IRQ_GPIOC_INT1   (MCXW72_IRQ_EXTINT + 64)
#define MCXW72_IRQ_GPIOD_INT0   (MCXW72_IRQ_EXTINT + 65)
#define MCXW72_IRQ_GPIOD_INT1   (MCXW72_IRQ_EXTINT + 66)
#define MCXW72_IRQ_ADC0         (MCXW72_IRQ_EXTINT + 71)
#define MCXW72_IRQ_CAN1         (MCXW72_IRQ_EXTINT + 76)
#define MCXW72_IRQ_DSP          (MCXW72_IRQ_EXTINT + 77)

#define MCXW72_IRQ_NEXTINT      (78)
#define NR_IRQS                 (MCXW72_IRQ_EXTINT + MCXW72_IRQ_NEXTINT)

/* NVIC priority levels: MCXW727C implements 3 priority bits (bits [7:5]) */

#define NVIC_SYSH_PRIORITY_MIN      0xe0 /* All implemented bits set = lowest priority */
#define NVIC_SYSH_PRIORITY_DEFAULT  0x80 /* Midpoint default */
#define NVIC_SYSH_PRIORITY_MAX      0x00 /* Highest priority */
#define NVIC_SYSH_PRIORITY_STEP     0x20 /* 3-bit priority step */
#define NVIC_SYSH_PRIORITY_SUBSTEP  0x20

#endif /* __VENDOR_NXP_CHIPS_MCXW72_INCLUDE_IRQ_H */
