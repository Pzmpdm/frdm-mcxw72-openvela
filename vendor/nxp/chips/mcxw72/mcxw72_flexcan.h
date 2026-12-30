/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_flexcan.h
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_MCXW72_FLEXCAN_H
#define __VENDOR_NXP_CHIPS_MCXW72_MCXW72_FLEXCAN_H

#include <stdbool.h>
#include <stdint.h>

int  mcxw72_flexcan_initialize(int intf);
int  mcxw72_flexcan_set_loopback(int intf, bool enable);
bool mcxw72_flexcan_get_loopback(int intf);
uint32_t mcxw72_flexcan_get_forced_down_count(int intf);

#endif /* __VENDOR_NXP_CHIPS_MCXW72_MCXW72_FLEXCAN_H */
