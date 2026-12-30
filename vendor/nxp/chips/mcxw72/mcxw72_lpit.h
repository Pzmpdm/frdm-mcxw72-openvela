/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_lpit.h
 *
 * NXP MCXW727C LPIT0 48 MHz 32-bit periodic timer lower-half (/dev/timer1).
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_MCXW72_LPIT_H
#define __VENDOR_NXP_CHIPS_MCXW72_MCXW72_LPIT_H

#include <nuttx/config.h>

#ifdef CONFIG_MCXW72_LPIT0
int mcxw72_lpit_initialize(const char *devpath, int channel);
#endif

#endif /* __VENDOR_NXP_CHIPS_MCXW72_MCXW72_LPIT_H */
