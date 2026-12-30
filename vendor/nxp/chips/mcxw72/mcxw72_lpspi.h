/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_lpspi.h
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_MCXW72_LPSPI_H
#define __VENDOR_NXP_CHIPS_MCXW72_MCXW72_LPSPI_H

#include <nuttx/spi/spi.h>

struct spi_dev_s *mcxw72_lpspibus_initialize(int bus);

#endif /* __VENDOR_NXP_CHIPS_MCXW72_MCXW72_LPSPI_H */
