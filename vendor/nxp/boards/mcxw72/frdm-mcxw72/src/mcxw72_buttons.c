/****************************************************************************
 * vendor/nxp/boards/mcxw72/frdm-mcxw72/src/mcxw72_buttons.c
 *
 * Button driver with real RGPIO edge interrupts for FRDM-MCXW72:
 *   SW2 (User Wake-up) : PTC6 (active-low,  GPIOC_INT0 IRQ 63)
 *   SW3 (ISP/BOOT_CFG) : PTA4 (active-high, GPIOA_INT0 IRQ 59)
 *   SW4 (User NMI)     : PTD1 (active-low,  GPIOD_INT0 IRQ 65)
 ****************************************************************************/

#include <nuttx/config.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>

#include <nuttx/arch.h>
#include <nuttx/board.h>
#include <nuttx/irq.h>
#include <arch/irq.h>
#include <arch/board/board.h>

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "mcxw72_gpio.h"

struct mcxw72_btn_cfg_s
{
  enum mcxw72_port_e port;
  uintptr_t          gpio_base;
  uint32_t           pin;
  int                irq;
  bool               active_high;
};

static const struct mcxw72_btn_cfg_s g_btn_cfg[NUM_BUTTONS] =
{
  [BUTTON_SW2] = { MCXW72_PORTC, MCXW72_GPIOC_BASE, 6u, MCXW72_IRQ_GPIOC_INT0, false },
  [BUTTON_SW3] = { MCXW72_PORTA, MCXW72_GPIOA_BASE, 4u, MCXW72_IRQ_GPIOA_INT0, true  },
  [BUTTON_SW4] = { MCXW72_PORTD, MCXW72_GPIOD_BASE, 1u, MCXW72_IRQ_GPIOD_INT0, false },
};

#ifdef CONFIG_ARCH_IRQBUTTONS
struct mcxw72_btn_irq_s
{
  xcpt_t handler;
  void  *arg;
};

static struct mcxw72_btn_irq_s g_btn_irqs[NUM_BUTTONS];

static int mcxw72_button_isr(int irq, void *context, void *arg)
{
  int id = (int)(intptr_t)arg;
  const struct mcxw72_btn_cfg_s *cfg = &g_btn_cfg[id];
  uint32_t mask = (1u << cfg->pin);
  uint32_t isfr = getreg32(MCXW72_RGPIO_ISFR0(cfg->gpio_base));

  if ((isfr & mask) != 0u)
    {
      /* W1C clear pin interrupt flag */

      putreg32(mask, MCXW72_RGPIO_ISFR0(cfg->gpio_base));
      if (g_btn_irqs[id].handler != NULL)
        {
          g_btn_irqs[id].handler(irq, context, g_btn_irqs[id].arg);
        }
    }

  return OK;
}
#endif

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
  int i;

  for (i = 0; i < NUM_BUTTONS; i++)
    {
      bool level = mcxw72_gpio_read(g_btn_cfg[i].port, g_btn_cfg[i].pin);
      if (level == g_btn_cfg[i].active_high)
        {
          set |= (1u << i);
        }
    }

  return set;
}

#ifdef CONFIG_ARCH_IRQBUTTONS
int board_button_irq(int id, xcpt_t irqhandler, void *arg)
{
  irqstate_t flags;
  const struct mcxw72_btn_cfg_s *cfg;
  uint32_t mask;
  int ret = OK;

  if (id < 0 || id >= NUM_BUTTONS)
    {
      return -EINVAL;
    }

  cfg  = &g_btn_cfg[id];
  mask = (1u << cfg->pin);

  flags = up_irq_save();

  if (irqhandler != NULL)
    {
      g_btn_irqs[id].handler = irqhandler;
      g_btn_irqs[id].arg     = arg;

      /* Clear any stale flag & enable either-edge IRQ0 on this pin */

      putreg32(mask, MCXW72_RGPIO_ISFR0(cfg->gpio_base));
      putreg32(MCXW72_RGPIO_ICR_IRQC_EITHER,
               MCXW72_RGPIO_ICR(cfg->gpio_base, cfg->pin));

      ret = irq_attach(cfg->irq, mcxw72_button_isr, (void *)(intptr_t)id);
      if (ret == OK)
        {
          up_enable_irq(cfg->irq);
        }
    }
  else
    {
      putreg32(MCXW72_RGPIO_ICR_IRQC_OFF,
               MCXW72_RGPIO_ICR(cfg->gpio_base, cfg->pin));
      putreg32(mask, MCXW72_RGPIO_ISFR0(cfg->gpio_base));
      up_disable_irq(cfg->irq);
      irq_detach(cfg->irq);
      g_btn_irqs[id].handler = NULL;
      g_btn_irqs[id].arg     = NULL;
    }

  up_irq_restore(flags);
  return ret;
}
#endif
