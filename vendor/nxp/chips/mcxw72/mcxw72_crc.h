/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_crc.h
 *
 * NXP MCXW727C hardware CRC0 engine (0x40023000, MRCC 0x08C).
 ****************************************************************************/

#ifndef __VENDOR_NXP_CHIPS_MCXW72_MCXW72_CRC_H
#define __VENDOR_NXP_CHIPS_MCXW72_MCXW72_CRC_H

#include <nuttx/config.h>
#include <stddef.h>
#include <stdint.h>

#ifdef CONFIG_MCXW72_CRC0

enum mcxw72_crc_mode_e
{
  MCXW72_CRC32_IEEE = 0,     /* Poly 0x04C11DB7, seed 0xFFFFFFFF, ref in/out, xorout 0xFFFFFFFF */
  MCXW72_CRC16_CCITT_FALSE,  /* Poly 0x1021, seed 0xFFFF, no ref, xorout 0 */
  MCXW72_CRC16_MODBUS,       /* Poly 0x8005, seed 0xFFFF, ref in/out, xorout 0 */
};

int mcxw72_crc_compute(enum mcxw72_crc_mode_e mode,
                       const uint8_t *data, size_t len,
                       uint32_t *out_crc);

#endif /* CONFIG_MCXW72_CRC0 */

#endif /* __VENDOR_NXP_CHIPS_MCXW72_MCXW72_CRC_H */
