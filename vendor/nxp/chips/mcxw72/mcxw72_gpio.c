/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_gpio.c
 ****************************************************************************/

#include <nuttx/config.h>
#include <stdbool.h>
#include <stdint.h>

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "mcxw72_clock.h"
#include "mcxw72_gpio.h"

static uintptr_t mcxw72_port_base(enum mcxw72_port_e port)
{
  switch (port)
    {
      case MCXW72_PORTA: return MCXW72_PORTA_BASE;
      case MCXW72_PORTB: return MCXW72_PORTB_BASE;
      case MCXW72_PORTC: return MCXW72_PORTC_BASE;
      case MCXW72_PORTD: return MCXW72_PORTD_BASE;
      default:           return MCXW72_PORTA_BASE;
    }
}

static uintptr_t mcxw72_gpio_base(enum mcxw72_port_e port)
{
  switch (port)
    {
      case MCXW72_PORTA: return MCXW72_GPIOA_BASE;
      case MCXW72_PORTB: return MCXW72_GPIOB_BASE;
      case MCXW72_PORTC: return MCXW72_GPIOC_BASE;
      case MCXW72_PORTD: return MCXW72_GPIOD_BASE;
      default:           return MCXW72_GPIOA_BASE;
    }
}

static void mcxw72_enable_port_gpio_clks(enum mcxw72_port_e port)
{
  switch (port)
    {
      case MCXW72_PORTA:
        mcxw72_mrcc_enable(MCXW72_MRCC_PORTA_OFF);
        mcxw72_mrcc_enable(MCXW72_MRCC_GPIOA_OFF);
        break;
      case MCXW72_PORTB:
        mcxw72_mrcc_enable(MCXW72_MRCC_PORTB_OFF);
        mcxw72_mrcc_enable(MCXW72_MRCC_GPIOB_OFF);
        break;
      case MCXW72_PORTC:
        mcxw72_mrcc_enable(MCXW72_MRCC_PORTC_OFF);
        mcxw72_mrcc_enable(MCXW72_MRCC_GPIOC_OFF);
        break;
      case MCXW72_PORTD:
      default:
        /* PORTD / GPIOD are always-on (kCLOCK_NOGATE) */
        break;
    }
}

void mcxw72_gpio_config_output(enum mcxw72_port_e port, uint32_t pin,
                               bool initial_high)
{
  uintptr_t pbase = mcxw72_port_base(port);
  uintptr_t gbase = mcxw72_gpio_base(port);
  uint32_t mask   = (1u << (pin & 31u));

  mcxw72_enable_port_gpio_clks(port);

  /* ALT1 = GPIO on MCXW727C PORT PCR (MUX=0 is Analog/Disabled; MUX=1 is GPIO) */

  mcxw72_port_set_pcr((uint32_t)pbase, pin, MCXW72_PORT_PCR_MUX(1u));

  /* Set initial output state before enabling output driver */

  if (initial_high)
    {
      putreg32(mask, MCXW72_RGPIO_PSOR(gbase));
    }
  else
    {
      putreg32(mask, MCXW72_RGPIO_PCOR(gbase));
    }

  modifyreg32(MCXW72_RGPIO_PDDR(gbase), 0u, mask);
}

void mcxw72_gpio_config_input(enum mcxw72_port_e port, uint32_t pin,
                              bool pull_en, bool pull_up)
{
  uintptr_t pbase = mcxw72_port_base(port);
  uintptr_t gbase = mcxw72_gpio_base(port);
  uint32_t mask   = (1u << (pin & 31u));
  uint32_t pcr    = MCXW72_PORT_PCR_MUX(1u);

  mcxw72_enable_port_gpio_clks(port);

  if (pull_en)
    {
      pcr |= MCXW72_PORT_PCR_PE;
      if (pull_up)
        {
          pcr |= MCXW72_PORT_PCR_PS;
        }
    }

  mcxw72_port_set_pcr((uint32_t)pbase, pin, pcr);
  modifyreg32(MCXW72_RGPIO_PDDR(gbase), mask, 0u);
}

void mcxw72_gpio_write(enum mcxw72_port_e port, uint32_t pin, bool high)
{
  uintptr_t gbase = mcxw72_gpio_base(port);
  uint32_t mask   = (1u << (pin & 31u));

  if (high)
    {
      putreg32(mask, MCXW72_RGPIO_PSOR(gbase));
    }
  else
    {
      putreg32(mask, MCXW72_RGPIO_PCOR(gbase));
    }
}

bool mcxw72_gpio_read(enum mcxw72_port_e port, uint32_t pin)
{
  uintptr_t gbase = mcxw72_gpio_base(port);
  return ((getreg32(MCXW72_RGPIO_PDIR(gbase)) >> (pin & 31u)) & 1u) != 0u;
}
