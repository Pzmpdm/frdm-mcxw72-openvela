/****************************************************************************
 * vendor/nxp/boards/mcxw72/frdm-mcxw72/include/board.h
 *
 * Pinout & board definitions for NXP FRDM-MCXW72 (SCH-91744 Rev D).
 ****************************************************************************/

#ifndef __VENDOR_NXP_BOARDS_MCXW72_FRDM_MCXW72_INCLUDE_BOARD_H
#define __VENDOR_NXP_BOARDS_MCXW72_FRDM_MCXW72_INCLUDE_BOARD_H

#include <nuttx/config.h>

/* Core clock frequency (FIRC 96 MHz) */

#define BOARD_CORECLK_FREQ      96000000u

/* Onboard LEDs (D13 RGB on GPIOA, D14 User Blue on GPIOC; active-low) */

#define BOARD_LED_GREEN         0 /* PTA19 */
#define BOARD_LED_BLUE          1 /* PTA20 */
#define BOARD_LED_RED           2 /* PTA21 */
#define BOARD_LED_USER_BLUE     3 /* PTC1  */
#define BOARD_NLEDS             4

/* LED bitmasks for userled / board_autoled */

#define BOARD_LED_GREEN_BIT     (1u << BOARD_LED_GREEN)
#define BOARD_LED_BLUE_BIT      (1u << BOARD_LED_BLUE)
#define BOARD_LED_RED_BIT       (1u << BOARD_LED_RED)
#define BOARD_LED_USER_BLUE_BIT (1u << BOARD_LED_USER_BLUE)

#define LED_STARTED             0
#define LED_HEAPALLOCATE        1
#define LED_IRQSENABLED         2
#define LED_STACKCREATED        3
#define LED_INIRQ               4
#define LED_SIGNAL              5
#define LED_ASSERTION           6
#define LED_PANIC               7

/* Onboard Buttons */

#define BUTTON_SW2              0 /* PTC6 (active-low) */
#define BUTTON_SW3              1 /* PTA4 (active-high, BOOT_CFG) */
#define BUTTON_SW4              2 /* PTD1 (active-low, NMI) */
#define NUM_BUTTONS             3

#define BUTTON_SW2_BIT          (1u << BUTTON_SW2)
#define BUTTON_SW3_BIT          (1u << BUTTON_SW3)
#define BUTTON_SW4_BIT          (1u << BUTTON_SW4)

#endif /* __VENDOR_NXP_BOARDS_MCXW72_FRDM_MCXW72_INCLUDE_BOARD_H */
