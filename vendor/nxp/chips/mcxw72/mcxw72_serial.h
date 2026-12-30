/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_serial.h
 *
 * NXP MCXW727C LPUART0/LPUART1 serial helpers.
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_MCXW72_SERIAL_H
#define __VENDOR_NXP_CHIPS_MCXW72_MCXW72_SERIAL_H

#include <nuttx/config.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef CONFIG_MCXW72_LPUART0
int mcxw72_lpuart0_set_loopback(bool enable);
uint32_t mcxw72_lpuart0_get_baud_reg(void);
#endif

#endif /* __VENDOR_NXP_CHIPS_MCXW72_MCXW72_SERIAL_H */
