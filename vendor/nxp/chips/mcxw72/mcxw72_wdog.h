/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_wdog.h
 *
 * Shared NXP WDOG32 low-level helpers (used by mcxw72_clock.c early boot
 * disable and NuttX /dev/watchdog0 lower-half driver).
 * Strictly operates on WDOG0 (0x4001A000); WDOG1 is never touched.
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_MCXW72_WDOG_H
#define __VENDOR_NXP_CHIPS_MCXW72_MCXW72_WDOG_H

#include <nuttx/config.h>
#include <stdint.h>

/* WDOG32 CS bitfields (MCXW727C PERI_WDOG.h) */

#define MCXW72_WDOG_CS_STOP       (1u << 0)
#define MCXW72_WDOG_CS_WAIT       (1u << 1)
#define MCXW72_WDOG_CS_DBG        (1u << 2)
#define MCXW72_WDOG_CS_UPDATE     (1u << 5)
#define MCXW72_WDOG_CS_INT        (1u << 6)
#define MCXW72_WDOG_CS_EN         (1u << 7)
#define MCXW72_WDOG_CS_CLK_SHIFT  8u
#define MCXW72_WDOG_CS_CLK_MASK   (0x3u << 8)
#define MCXW72_WDOG_CS_CLK(x)     (((uint32_t)(x) & 0x3u) << 8)
#define MCXW72_WDOG_CS_RCS        (1u << 10)
#define MCXW72_WDOG_CS_ULK        (1u << 11)
#define MCXW72_WDOG_CS_PRES       (1u << 12)
#define MCXW72_WDOG_CS_CMD32EN    (1u << 13)
#define MCXW72_WDOG_CS_FLG        (1u << 14)
#define MCXW72_WDOG_CS_WIN        (1u << 15)

#define MCXW72_WDOG_REFRESH_KEY   0xB480A602u

/* Shared low-level WDOG32 unlock/reconfigure & refresh helpers */

int  mcxw72_wdog32_reconfig(uintptr_t base, uint32_t cs_val,
                            uint16_t toval, uint16_t win);
void mcxw72_wdog32_refresh(uintptr_t base);
int  mcxw72_wdog0_disable_early(void);

#ifdef CONFIG_MCXW72_WDOG0
int  mcxw72_wdog_initialize(const char *devpath);
#endif

#endif /* __VENDOR_NXP_CHIPS_MCXW72_MCXW72_WDOG_H */
