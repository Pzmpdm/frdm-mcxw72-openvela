/****************************************************************************
 * vendor/nxp/chips/mcxw72/include/chip.h
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_INCLUDE_CHIP_H
#define __VENDOR_NXP_CHIPS_MCXW72_INCLUDE_CHIP_H

#include <nuttx/config.h>

/* MCXW727C memory geometry (Non-Secure alias) */

#define MCXW72_FLASH_BASE    0x00000000u
#define MCXW72_FLASH_SIZE    (2048u * 1024u) /* 2 MB internal program flash */

#define MCXW72_CTCM_BASE     0x04000000u
#define MCXW72_CTCM_SIZE     (32u * 1024u)   /* 32 KB Code-TCM */

#define MCXW72_STCM_BASE     0x20000000u
#define MCXW72_STCM_MAIN_SZ  (232u * 1024u)  /* 232 KB main System-TCM */
#define MCXW72_STCM_TOTAL_SZ (240u * 1024u)  /* 240 KB incl. 8 KB VBAT top bank */

#define MCXW72_SMU2_BASE     0x489C0000u
#define MCXW72_SMU2_SIZE     (80u * 1024u)   /* Shared memory with NBU core */

#endif /* __VENDOR_NXP_CHIPS_MCXW72_INCLUDE_CHIP_H */
