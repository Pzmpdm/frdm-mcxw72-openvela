/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_rtc.h
 *
 * NXP MCXW727C 32.768 kHz RTC lower-half driver (/dev/rtc0) + kernel RTC
 * hooks (up_rtc_initialize / up_rtc_time / up_rtc_settime).
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_MCXW72_RTC_H
#define __VENDOR_NXP_CHIPS_MCXW72_MCXW72_RTC_H

#include <nuttx/config.h>

#ifdef CONFIG_MCXW72_RTC
int mcxw72_rtc_register(int minor);
#endif

#endif /* __VENDOR_NXP_CHIPS_MCXW72_MCXW72_RTC_H */
