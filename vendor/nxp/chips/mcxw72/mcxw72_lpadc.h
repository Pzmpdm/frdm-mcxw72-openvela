/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_lpadc.h
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_MCXW72_LPADC_H
#define __VENDOR_NXP_CHIPS_MCXW72_MCXW72_LPADC_H

#include <stdint.h>

int mcxw72_lpadc0_init(void);
int mcxw72_lpadc0_read_ch2b(uint16_t *out_raw);

#endif /* __VENDOR_NXP_CHIPS_MCXW72_MCXW72_LPADC_H */
