/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_lpi2c.h
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_MCXW72_LPI2C_H
#define __VENDOR_NXP_CHIPS_MCXW72_MCXW72_LPI2C_H

#include <nuttx/i2c/i2c_master.h>

struct i2c_master_s *mcxw72_i2cbus_initialize(int port);

#endif /* __VENDOR_NXP_CHIPS_MCXW72_MCXW72_LPI2C_H */
