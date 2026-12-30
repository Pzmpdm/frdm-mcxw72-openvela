/****************************************************************************
 * vendor/nxp/chips/mcxw72/hardware/mcxw72_memorymap.h
 *
 * Register base addresses and bitfield definitions for NXP MCXW727C
 * (cm33_core0, Non-Secure alias @ 0x40000000 / 0x48000000).
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_HARDWARE_MCXW72_MEMORYMAP_H
#define __VENDOR_NXP_CHIPS_MCXW72_HARDWARE_MCXW72_MEMORYMAP_H

#include <stdint.h>

/* Peripheral Base Addresses */

#define MCXW72_WDOG0_BASE       0x4001A000u
#define MCXW72_WDOG1_BASE       0x4001B000u
#define MCXW72_MRCC0_BASE       0x4001C000u
#define MCXW72_SCG0_BASE        0x4001E000u
#define MCXW72_CCM32K_BASE      0x4001F000u
#define MCXW72_FMU0_BASE        0x40020000u
#define MCXW72_CRC0_BASE        0x40023000u
#define MCXW72_RTC_BASE         0x4002C000u
#define MCXW72_LPTMR0_BASE      0x4002D000u
#define MCXW72_LPTMR1_BASE      0x4002E000u
#define MCXW72_LPIT0_BASE       0x4002F000u
#define MCXW72_TPM0_BASE        0x40031000u
#define MCXW72_TPM1_BASE        0x40032000u
#define MCXW72_LPI2C0_BASE      0x40033000u
#define MCXW72_LPI2C1_BASE      0x40034000u
#define MCXW72_LPSPI0_BASE      0x40036000u
#define MCXW72_LPSPI1_BASE      0x40037000u
#define MCXW72_LPUART0_BASE     0x40038000u
#define MCXW72_LPUART1_BASE     0x40039000u
#define MCXW72_CAN0_BASE        0x4003B000u
#define MCXW72_PORTA_BASE       0x40042000u
#define MCXW72_PORTB_BASE       0x40043000u
#define MCXW72_PORTC_BASE       0x40044000u
#define MCXW72_PORTD_BASE       0x40045000u
#define MCXW72_GPIOD_BASE       0x40046000u
#define MCXW72_ADC0_BASE        0x40047000u
#define MCXW72_VREF0_BASE       0x4004A000u
#define MCXW72_GPIOA_BASE       0x48010000u
#define MCXW72_GPIOB_BASE       0x48020000u
#define MCXW72_GPIOC_BASE       0x48030000u

/* WDOG0/1 Registers */

#define MCXW72_WDOG_CS_OFFSET       0x00u
#define MCXW72_WDOG_CNT_OFFSET      0x04u
#define MCXW72_WDOG_TOVAL_OFFSET    0x08u
#define MCXW72_WDOG_WIN_OFFSET      0x0Cu
#define MCXW72_WDOG_UNLOCK_KEY      0xD928C520u
#define MCXW72_WDOG_CS_EN           (1u << 7)
#define MCXW72_WDOG_CS_UPDATE       (1u << 5)

/* SCG0 Registers */

#define MCXW72_SCG_CSR              (MCXW72_SCG0_BASE + 0x010u)
#define MCXW72_SCG_RCCR             (MCXW72_SCG0_BASE + 0x014u)
#define MCXW72_SCG_SOSCCSR          (MCXW72_SCG0_BASE + 0x100u)
#define MCXW72_SCG_FIRCCSR          (MCXW72_SCG0_BASE + 0x300u)
#define MCXW72_SCG_FIRCCFG          (MCXW72_SCG0_BASE + 0x308u)

#define MCXW72_SCG_CSR_SCS_SHIFT    24u
#define MCXW72_SCG_CSR_SCS_MASK     (0x7u << 24)
#define MCXW72_SCG_SCS_FIRC         3u
#define MCXW72_SCG_FIRCCSR_EN       (1u << 0)
#define MCXW72_SCG_FIRCCSR_PERIPH_EN (0x7u << 8) /* SCLK/FCLK/TCLK periph en */
#define MCXW72_SCG_FIRCCSR_VLD      (1u << 24)
#define MCXW72_SCG_FIRCCFG_96MHZ    2u

/* MRCC0 Peripheral Clock Control Register Offsets */

#define MCXW72_MRCC_WDOG0_OFF       0x068u
#define MCXW72_MRCC_CRC0_OFF        0x08Cu
#define MCXW72_MRCC_LPIT0_OFF       0x0BCu
#define MCXW72_MRCC_TPM0_OFF        0x0C4u
#define MCXW72_MRCC_TPM1_OFF        0x0C8u
#define MCXW72_MRCC_LPI2C0_OFF      0x0CCu
#define MCXW72_MRCC_LPI2C1_OFF      0x0D0u
#define MCXW72_MRCC_LPSPI0_OFF      0x0D8u
#define MCXW72_MRCC_LPSPI1_OFF      0x0DCu
#define MCXW72_MRCC_LPUART0_OFF     0x0E0u
#define MCXW72_MRCC_LPUART1_OFF     0x0E4u
#define MCXW72_MRCC_CAN0_OFF        0x0ECu
#define MCXW72_MRCC_PORTA_OFF       0x108u
#define MCXW72_MRCC_PORTB_OFF       0x10Cu
#define MCXW72_MRCC_PORTC_OFF       0x110u
#define MCXW72_MRCC_LPADC0_OFF      0x11Cu
#define MCXW72_MRCC_VREF0_OFF       0x128u
#define MCXW72_MRCC_GPIOA_OFF       0x404u
#define MCXW72_MRCC_GPIOB_OFF       0x408u
#define MCXW72_MRCC_GPIOC_OFF       0x40Cu

#define MCXW72_MRCC_CC_MASK         (0x3u << 0)
#define MCXW72_MRCC_CC_ENABLE       (0x1u << 0)
#define MCXW72_MRCC_MUX_SHIFT       4u
#define MCXW72_MRCC_MUX_MASK        (0x7u << 4)
#define MCXW72_MRCC_DIV_SHIFT       8u
#define MCXW72_MRCC_DIV_MASK        (0xFu << 8)
#define MCXW72_MRCC_RSTB            (1u << 30)
#define MCXW72_MRCC_PR              (1u << 31)

/* MRCC Clock Sources (fsl_clock.h) */

#define MCXW72_MRCC_SRC_FRO6M       2u
#define MCXW72_MRCC_SRC_FRO192M     3u
#define MCXW72_MRCC_SRC_SOSC        4u
#define MCXW72_MRCC_SRC_32K         5u

/* PORT PCR Registers (PCR0 starts at offset 0x80 on MCXW727C!) */

#define MCXW72_PORT_PCR(base, pin)  ((base) + 0x80u + ((uint32_t)(pin) * 4u))
#define MCXW72_PORT_PCR_PS          (1u << 0)   /* 1=Pull-Up, 0=Pull-Down */
#define MCXW72_PORT_PCR_PE          (1u << 1)   /* Pull Enable */
#define MCXW72_PORT_PCR_ODE         (1u << 5)   /* Open-Drain Enable */
#define MCXW72_PORT_PCR_DSE         (1u << 6)   /* High Drive Strength */
#define MCXW72_PORT_PCR_MUX_SHIFT   8u
#define MCXW72_PORT_PCR_MUX(alt)    (((uint32_t)(alt) & 0xFu) << 8)

/* RGPIO Registers */

#define MCXW72_RGPIO_PDOR(base)     ((base) + 0x40u)
#define MCXW72_RGPIO_PSOR(base)     ((base) + 0x44u)
#define MCXW72_RGPIO_PCOR(base)     ((base) + 0x48u)
#define MCXW72_RGPIO_PTOR(base)     ((base) + 0x4Cu)
#define MCXW72_RGPIO_PDIR(base)     ((base) + 0x50u)
#define MCXW72_RGPIO_PDDR(base)     ((base) + 0x54u)
#define MCXW72_RGPIO_ICR(base, pin) ((base) + 0x80u + ((uint32_t)(pin) * 4u))
#define MCXW72_RGPIO_ISFR0(base)    ((base) + 0x120u)
#define MCXW72_RGPIO_ISFR1(base)    ((base) + 0x124u)

#define MCXW72_RGPIO_ICR_IRQC_OFF    (0x0u << 16)
#define MCXW72_RGPIO_ICR_IRQC_RISING (0x9u << 16)
#define MCXW72_RGPIO_ICR_IRQC_FALL   (0xAu << 16)
#define MCXW72_RGPIO_ICR_IRQC_EITHER (0xBu << 16)
#define MCXW72_RGPIO_ICR_ISF         (1u << 24)

/* LPUART Registers */

#define MCXW72_LPUART_GLOBAL_OFF    0x08u
#define MCXW72_LPUART_BAUD_OFF      0x10u
#define MCXW72_LPUART_STAT_OFF      0x14u
#define MCXW72_LPUART_CTRL_OFF      0x18u
#define MCXW72_LPUART_DATA_OFF      0x1Cu
#define MCXW72_LPUART_FIFO_OFF      0x28u
#define MCXW72_LPUART_WATER_OFF     0x2Cu

#define MCXW72_LPUART_GLOBAL_RST    (1u << 1)

#define MCXW72_LPUART_BAUD_SBR_MASK (0x1FFFu)
#define MCXW72_LPUART_BAUD_OSR(x)   (((uint32_t)(x) & 0x1Fu) << 24)
#define MCXW72_LPUART_BAUD_BOTHEDGE (1u << 17)

#define MCXW72_LPUART_STAT_PF       (1u << 16)
#define MCXW72_LPUART_STAT_FE       (1u << 17)
#define MCXW72_LPUART_STAT_NF       (1u << 18)
#define MCXW72_LPUART_STAT_OR       (1u << 19)
#define MCXW72_LPUART_STAT_RDRF     (1u << 21)
#define MCXW72_LPUART_STAT_TC       (1u << 22)
#define MCXW72_LPUART_STAT_TDRE     (1u << 23)
#define MCXW72_LPUART_STAT_ERR_MASK (MCXW72_LPUART_STAT_PF | \
                                     MCXW72_LPUART_STAT_FE | \
                                     MCXW72_LPUART_STAT_NF | \
                                     MCXW72_LPUART_STAT_OR)

#define MCXW72_LPUART_CTRL_RE       (1u << 18)
#define MCXW72_LPUART_CTRL_TE       (1u << 19)
#define MCXW72_LPUART_CTRL_RIE      (1u << 21)
#define MCXW72_LPUART_CTRL_TCIE     (1u << 22)
#define MCXW72_LPUART_CTRL_TIE      (1u << 23)

#define MCXW72_LPUART_FIFO_RXFE     (1u << 3)
#define MCXW72_LPUART_FIFO_TXFE     (1u << 7)

#endif /* __VENDOR_NXP_CHIPS_MCXW72_HARDWARE_MCXW72_MEMORYMAP_H */
