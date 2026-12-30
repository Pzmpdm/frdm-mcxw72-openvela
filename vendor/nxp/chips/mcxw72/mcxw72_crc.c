/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_crc.c
 *
 * NXP MCXW727C hardware CRC0 driver (0x40023000, MRCC 0x08C, PERI_CRC.h).
 *
 * Verified byte-feeding & readback semantics (NXP fsl_crc.c):
 *   - 8-bit data writes go to DATALL (offset 0x00, 8-bit store).
 *   - TOT=1 transposes bits within each written byte (refin=true).
 *   - TOTR=2 transposes both bits and bytes on read (refout=true).
 *   - In 16-bit mode (TCRC=0) with TOTR >= 2, the hardware result appears
 *     in DATA[31:16] (CRC_Get16bitResult in fsl_crc.c).
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <nuttx/mutex.h>

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "mcxw72_clock.h"
#include "mcxw72_crc.h"

#ifdef CONFIG_MCXW72_CRC0

#define CRC_DATA_OFF        0x00u
#define CRC_GPOLY_OFF       0x04u
#define CRC_CTRL_OFF        0x08u

#define CRC_CTRL_TCRC       (1u << 24)
#define CRC_CTRL_WAS        (1u << 25)
#define CRC_CTRL_FXOR       (1u << 26)
#define CRC_CTRL_TOTR(x)    (((uint32_t)(x) & 0x3u) << 28)
#define CRC_CTRL_TOT(x)     (((uint32_t)(x) & 0x3u) << 30)

static mutex_t g_crc0_lock = NXMUTEX_INITIALIZER;
static bool    g_crc0_clocked = false;

int mcxw72_crc_compute(enum mcxw72_crc_mode_e mode,
                       const uint8_t *data, size_t len,
                       uint32_t *out_crc)
{
  uint32_t poly;
  uint32_t seed;
  uint32_t ctrl_base;
  uint32_t totr;
  bool is_32bit;
  size_t i;
  uint32_t res;

  if (out_crc == NULL || (data == NULL && len > 0))
    {
      return -EINVAL;
    }

  switch (mode)
    {
      case MCXW72_CRC32_IEEE:
        /* IEEE 802.3 CRC-32 ("123456789" -> 0xCBF43926) */

        poly      = 0x04C11DB7u;
        seed      = 0xFFFFFFFFu;
        totr      = 2u;
        is_32bit  = true;
        ctrl_base = CRC_CTRL_TCRC | CRC_CTRL_FXOR |
                    CRC_CTRL_TOT(1u) | CRC_CTRL_TOTR(totr);
        break;

      case MCXW72_CRC16_CCITT_FALSE:
        /* CRC-16/CCITT-FALSE ("123456789" -> 0x29B1) */

        poly      = 0x00001021u;
        seed      = 0x0000FFFFu;
        totr      = 0u;
        is_32bit  = false;
        ctrl_base = CRC_CTRL_TOT(0u) | CRC_CTRL_TOTR(totr);
        break;

      case MCXW72_CRC16_MODBUS:
        /* CRC-16/MODBUS ("123456789" -> 0x4B37) */

        poly      = 0x00008005u;
        seed      = 0x0000FFFFu;
        totr      = 2u;
        is_32bit  = false;
        ctrl_base = CRC_CTRL_TOT(1u) | CRC_CTRL_TOTR(totr);
        break;

      default:
        return -EINVAL;
    }

  {
    int ret = nxmutex_lock(&g_crc0_lock);
    if (ret < 0)
      {
        return ret;
      }
  }

  if (!g_crc0_clocked)
    {
      mcxw72_mrcc_enable(MCXW72_MRCC_CRC0_OFF);
      g_crc0_clocked = true;
    }

  /* 1. Write polynomial & configure CTRL with WAS=1 to load seed */

  putreg32(ctrl_base | CRC_CTRL_WAS, MCXW72_CRC0_BASE + CRC_CTRL_OFF);
  putreg32(poly, MCXW72_CRC0_BASE + CRC_GPOLY_OFF);
  putreg32(seed, MCXW72_CRC0_BASE + CRC_DATA_OFF);

  /* 2. Clear WAS=0 and stream payload bytes via 8-bit DATALL (offset 0x00) */

  putreg32(ctrl_base, MCXW72_CRC0_BASE + CRC_CTRL_OFF);
  for (i = 0; i < len; i++)
    {
      putreg8(data[i], MCXW72_CRC0_BASE + CRC_DATA_OFF);
    }

  /* 3. Read final checksum per NXP fsl_crc.c */

  res = getreg32(MCXW72_CRC0_BASE + CRC_DATA_OFF);
  if (!is_32bit)
    {
      res = (totr >= 2u) ? ((res >> 16) & 0xFFFFu) : (res & 0xFFFFu);
    }

  nxmutex_unlock(&g_crc0_lock);

  *out_crc = res;
  return OK;
}

#endif /* CONFIG_MCXW72_CRC0 */
