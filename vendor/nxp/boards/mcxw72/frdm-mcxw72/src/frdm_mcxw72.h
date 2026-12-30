/****************************************************************************
 * vendor/nxp/boards/mcxw72/frdm-mcxw72/src/frdm_mcxw72.h
 ****************************************************************************/

#ifndef __VENDOR_NXP_BOARDS_MCXW72_FRDM_MCXW72_SRC_FRDM_MCXW72_H
#define __VENDOR_NXP_BOARDS_MCXW72_FRDM_MCXW72_SRC_FRDM_MCXW72_H

#include <nuttx/config.h>

#ifdef CONFIG_MCXW72_LPI2C1
#  include <nuttx/i2c/i2c_master.h>
int fxls8964af_uorb_register(struct i2c_master_s *i2c, int devno);
#endif

#ifdef CONFIG_FRDM_MCXW72_ALS_PT19
int als_pt19_uorb_register(int devno);
#endif

int frdm_mcxw72_bringup(void);

#endif /* __VENDOR_NXP_BOARDS_MCXW72_FRDM_MCXW72_SRC_FRDM_MCXW72_H */
