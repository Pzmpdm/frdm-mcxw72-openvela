/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_gpio.h
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_MCXW72_GPIO_H
#define __VENDOR_NXP_CHIPS_MCXW72_MCXW72_GPIO_H

#include <stdbool.h>
#include <stdint.h>

enum mcxw72_port_e
{
  MCXW72_PORTA = 0,
  MCXW72_PORTB = 1,
  MCXW72_PORTC = 2,
  MCXW72_PORTD = 3,
};

void mcxw72_gpio_config_output(enum mcxw72_port_e port, uint32_t pin,
                               bool initial_high);
void mcxw72_gpio_config_input(enum mcxw72_port_e port, uint32_t pin,
                              bool pull_en, bool pull_up);
void mcxw72_gpio_write(enum mcxw72_port_e port, uint32_t pin, bool high);
bool mcxw72_gpio_read(enum mcxw72_port_e port, uint32_t pin);

#endif /* __VENDOR_NXP_CHIPS_MCXW72_MCXW72_GPIO_H */
