/****************************************************************************
 * vendor/nxp/boards/mcxw72/frdm-mcxw72/src/mcxw72_userleds.c
 *
 * Auto-LED & User-LED driver for FRDM-MCXW72:
 *   D13 Green     : PTA19 (active-low)
 *   D13 Blue      : PTA20 (active-low)
 *   D13 Red       : PTA21 (active-low)
 *   D14 User Blue : PTC1  (active-low)
 ****************************************************************************/

#include <nuttx/config.h>
#include <stdbool.h>
#include <stdint.h>

#include <nuttx/board.h>
#include <nuttx/irq.h>
#include <arch/board/board.h>

#include "mcxw72_gpio.h"
#ifdef CONFIG_MCXW72_TPM0_PWM
#  include "mcxw72_tpm.h"
#endif

static inline bool mcxw72_led_owned_by_pwm(int led)
{
#ifdef CONFIG_MCXW72_TPM0_PWM
  return (led != BOARD_LED_USER_BLUE) && mcxw72_tpm0_owns_d13();
#else
  (void)led;
  return false;
#endif
}

struct mcxw72_led_pin_s
{
  enum mcxw72_port_e port;
  uint32_t           pin;
};

static const struct mcxw72_led_pin_s g_led_pins[BOARD_NLEDS] =
{
  [BOARD_LED_GREEN]     = { MCXW72_PORTA, 19u },
  [BOARD_LED_BLUE]      = { MCXW72_PORTA, 20u },
  [BOARD_LED_RED]       = { MCXW72_PORTA, 21u },
  [BOARD_LED_USER_BLUE] = { MCXW72_PORTC,  1u },
};

static void mcxw72_leds_hw_init(void)
{
  static bool inited = false;
  int i;

  if (inited)
    {
      return;
    }

  for (i = 0; i < BOARD_NLEDS; i++)
    {
      /* Active-low: initialize HIGH (OFF) */

      mcxw72_gpio_config_output(g_led_pins[i].port, g_led_pins[i].pin, true);
    }

  inited = true;
}

#ifdef CONFIG_ARCH_LEDS
void board_autoled_initialize(void)
{
  mcxw72_leds_hw_init();
}

void board_autoled_on(int led)
{
  irqstate_t flags;

  mcxw72_leds_hw_init();
  flags = up_irq_save();
  switch (led)
    {
      case LED_STARTED:
      case LED_HEAPALLOCATE:
      case LED_IRQSENABLED:
      case LED_STACKCREATED:
        if (!mcxw72_led_owned_by_pwm(BOARD_LED_GREEN))
          {
            mcxw72_gpio_write(MCXW72_PORTA, 19u, false); /* Green ON */
          }
        break;
      case LED_ASSERTION:
      case LED_PANIC:
        if (!mcxw72_led_owned_by_pwm(BOARD_LED_RED))
          {
            mcxw72_gpio_write(MCXW72_PORTA, 21u, false); /* Red ON */
          }
        if (!mcxw72_led_owned_by_pwm(BOARD_LED_GREEN))
          {
            mcxw72_gpio_write(MCXW72_PORTA, 19u, true);  /* Green OFF */
          }
        break;
      default:
        break;
    }
  up_irq_restore(flags);
}

void board_autoled_off(int led)
{
  irqstate_t flags = up_irq_save();

  if ((led == LED_PANIC || led == LED_ASSERTION) &&
      !mcxw72_led_owned_by_pwm(BOARD_LED_RED))
    {
      mcxw72_gpio_write(MCXW72_PORTA, 21u, true);
    }

  up_irq_restore(flags);
}
#endif

uint32_t board_userled_initialize(void)
{
  mcxw72_leds_hw_init();
  return BOARD_NLEDS;
}

void board_userled(int led, bool ledon)
{
  irqstate_t flags;

  mcxw72_leds_hw_init();
  if (led >= 0 && led < BOARD_NLEDS)
    {
      /* Serialize ownership check + GPIO write atomically against TPM0 */

      flags = up_irq_save();
      if (!mcxw72_led_owned_by_pwm(led))
        {
          /* Active-low: ledon=true drives pin LOW */

          mcxw72_gpio_write(g_led_pins[led].port, g_led_pins[led].pin, !ledon);
        }
      up_irq_restore(flags);
    }
}

void board_userled_all(uint32_t ledset)
{
  irqstate_t flags;
  int i;

  mcxw72_leds_hw_init();
  flags = up_irq_save();
  for (i = 0; i < BOARD_NLEDS; i++)
    {
      if (!mcxw72_led_owned_by_pwm(i))
        {
          bool on = ((ledset & (1u << i)) != 0u);
          mcxw72_gpio_write(g_led_pins[i].port, g_led_pins[i].pin, !on);
        }
    }
  up_irq_restore(flags);
}
