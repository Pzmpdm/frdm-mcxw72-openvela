/****************************************************************************
 * vendor/nxp/chips/mcxw72/hardware/mcxw72_tpm.h
 *
 * Register offsets and bitfields for NXP MCXW727C TPM (Timer/PWM Module)
 * Derived from official NXP MCXW727C PERI_TPM.h.
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_HARDWARE_MCXW72_TPM_H
#define __VENDOR_NXP_CHIPS_MCXW72_HARDWARE_MCXW72_TPM_H

#include <stdint.h>

/* Register Offsets */

#define MCXW72_TPM_VERID_OFF        0x00u
#define MCXW72_TPM_PARAM_OFF        0x04u
#define MCXW72_TPM_GLOBAL_OFF       0x08u
#define MCXW72_TPM_SC_OFF           0x10u
#define MCXW72_TPM_CNT_OFF          0x14u
#define MCXW72_TPM_MOD_OFF          0x18u
#define MCXW72_TPM_STATUS_OFF       0x1Cu
#define MCXW72_TPM_CnSC_OFF(n)      (0x20u + ((uint32_t)(n) * 8u))
#define MCXW72_TPM_CnV_OFF(n)       (0x24u + ((uint32_t)(n) * 8u))
#define MCXW72_TPM_COMBINE_OFF      0x64u
#define MCXW72_TPM_TRIG_OFF         0x6Cu
#define MCXW72_TPM_POL_OFF          0x70u
#define MCXW72_TPM_FILTER_OFF       0x78u
#define MCXW72_TPM_QDCTRL_OFF       0x80u
#define MCXW72_TPM_CONF_OFF         0x84u

/* GLOBAL Register */

#define MCXW72_TPM_GLOBAL_NOUPDATE  (1u << 0)
#define MCXW72_TPM_GLOBAL_RST       (1u << 1)

/* SC Register */

#define MCXW72_TPM_SC_PS_SHIFT      0u
#define MCXW72_TPM_SC_PS_MASK       (0x7u << 0)
#define MCXW72_TPM_SC_PS(x)         (((uint32_t)(x) & 0x7u) << 0)
#define MCXW72_TPM_SC_CMOD_SHIFT    3u
#define MCXW72_TPM_SC_CMOD_MASK     (0x3u << 3)
#define MCXW72_TPM_SC_CMOD_OFF      (0x0u << 3)
#define MCXW72_TPM_SC_CMOD_LPTPM    (0x1u << 3)
#define MCXW72_TPM_SC_CPWMS         (1u << 5)
#define MCXW72_TPM_SC_TOIE          (1u << 6)
#define MCXW72_TPM_SC_TOF           (1u << 7)
#define MCXW72_TPM_SC_DMA           (1u << 8)

/* CnSC Register */

#define MCXW72_TPM_CnSC_DMA         (1u << 0)
#define MCXW72_TPM_CnSC_ELSA        (1u << 2)
#define MCXW72_TPM_CnSC_ELSB        (1u << 3)
#define MCXW72_TPM_CnSC_MSA         (1u << 4)
#define MCXW72_TPM_CnSC_MSB         (1u << 5)
#define MCXW72_TPM_CnSC_CHIE        (1u << 6)
#define MCXW72_TPM_CnSC_CHF         (1u << 7)

/* Edge-aligned PWM modes (CPWMS = 0, MSB = 1, MSA = 0) */

#define MCXW72_TPM_EPWM_LOWTRUE     (MCXW72_TPM_CnSC_MSB | MCXW72_TPM_CnSC_ELSA)
#define MCXW72_TPM_EPWM_HIGHTRUE    (MCXW72_TPM_CnSC_MSB | MCXW72_TPM_CnSC_ELSB)

/* POL Register */

#define MCXW72_TPM_POL_CH(n)        (1u << (n))

#endif /* __VENDOR_NXP_CHIPS_MCXW72_HARDWARE_MCXW72_TPM_H */
