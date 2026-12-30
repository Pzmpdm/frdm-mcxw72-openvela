/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_clock.h
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_MCXW72_CLOCK_H
#define __VENDOR_NXP_CHIPS_MCXW72_MCXW72_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

#define MCXW72_CORE_CLK_HZ   96000000u
#define MCXW72_FRO192M_HZ    192000000u

int  mcxw72_clock_init(void);
bool mcxw72_clock_is_ready(void);
void mcxw72_mrcc_enable(uint32_t mrcc_offset);
void mcxw72_mrcc_config(uint32_t mrcc_offset, uint32_t src_mux, uint32_t div_minus_1);
void mcxw72_port_set_pcr(uint32_t port_base, uint32_t pin, uint32_t pcr_val);
void mcxw72_lowsetup(void);

#endif /* __VENDOR_NXP_CHIPS_MCXW72_MCXW72_CLOCK_H */
