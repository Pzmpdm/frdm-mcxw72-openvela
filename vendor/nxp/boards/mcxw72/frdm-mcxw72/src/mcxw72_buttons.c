/****************************************************************************
 * vendor/nxp/boards/mcxw72/frdm-mcxw72/src/mcxw72_buttons.c
 *
 * Button driver for FRDM-MCXW72:
 *   SW2 (User Wake-up) : PTC6 (active-low)
 *   SW3 (ISP/BOOT_CFG) : PTA4 (active-high)
 *   SW4 (User NMI)     : PTD1 (active-low)
 ****************************************************************************/

#include <nuttx/config.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>

#include <nuttx/board.h>
#include <nuttx/irq.h>
#include <arch/board/board.h>

#include "mcxw72_gpio.h"

uint32_t board_button_initialize(void)
{
  mcxw72_gpio_config_input(MCXW72_PORTC, 6u, true, true);
  mcxw72_gpio_config_input(MCXW72_PORTA, 4u, false, false);
  mcxw72_gpio_config_input(MCXW72_PORTD, 1u, true, true);
  return NUM_BUTTONS;
}

uint32_t board_buttons(void)
{
  uint32_t set = 0u;

  if (!mcxw72_gpio_read(MCXW72_PORTC, 6u))
    {
      set |= BUTTON_SW2_BIT;
    }

  if (mcxw72_gpio_read(MCXW72_PORTA, 4u))
    {
      set |= BUTTON_SW3_BIT;
    }

  if (!mcxw72_gpio_read(MCXW72_PORTD, 1u))
    {
      set |= BUTTON_SW4_BIT;
    }

  return set;
}

#ifdef CONFIG_ARCH_IRQBUTTONS
int board_button_irq(int id, xcpt_t irqhandler, void *arg)
{
  UNUSED(id);
  UNUSED(irqhandler);
  UNUSED(arg);
  return OK;
}
#endif
