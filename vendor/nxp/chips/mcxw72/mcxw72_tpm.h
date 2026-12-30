/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_tpm.h
 *
 * NXP MCXW727C TPM0 3-channel RGB PWM lower-half driver interface.
 *
 * FRDM-MCXW72 D13 RGB mapping (ALT5):
 *   PWM Channel 1 (TPM0_CH0): PTA21 -> D13 Red   (active-low)
 *   PWM Channel 2 (TPM0_CH1): PTA20 -> D13 Blue  (active-low)
 *   PWM Channel 3 (TPM0_CH2): PTA19 -> D13 Green (active-low)
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_MCXW72_TPM_H
#define __VENDOR_NXP_CHIPS_MCXW72_MCXW72_TPM_H

#include <nuttx/config.h>
#include <stdbool.h>

#ifdef CONFIG_MCXW72_TPM0_PWM

int  mcxw72_tpm_pwm_initialize(const char *devpath, int timer);
bool mcxw72_tpm0_owns_d13(void);

#endif /* CONFIG_MCXW72_TPM0_PWM */

#endif /* __VENDOR_NXP_CHIPS_MCXW72_MCXW72_TPM_H */
