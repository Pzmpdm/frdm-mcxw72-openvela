/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_lpi2c.c
 *
 * LPI2C master driver for NXP MCXW727C (LPI2C1 on PTB4=SDA, PTB5=SCL, ALT4).
 * Supports multi-message transfers with Repeated-START (I2C_M_NOSTOP),
 * TX FIFO capacity checking on every command, and STOP completion checking.
 ****************************************************************************/

#include <nuttx/config.h>

#include <stdint.h>
#include <stdbool.h>
#include <errno.h>
#include <debug.h>

#include <nuttx/mutex.h>
#include <nuttx/i2c/i2c_master.h>

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "mcxw72_clock.h"
#include "mcxw72_lpi2c.h"

#ifdef CONFIG_MCXW72_LPI2C1

#define LPI2C_MCR_OFF       0x10u
#define LPI2C_MSR_OFF       0x14u
#define LPI2C_MCFGR1_OFF    0x24u
#define LPI2C_MCCR0_OFF     0x48u
#define LPI2C_MFCR_OFF      0x58u
#define LPI2C_MFSR_OFF      0x5Cu
#define LPI2C_MTDR_OFF      0x60u
#define LPI2C_MRDR_OFF      0x70u

#define LPI2C_MCR_MEN       (1u << 0)
#define LPI2C_MCR_RST       (1u << 1)
#define LPI2C_MCR_RTF       (1u << 8)
#define LPI2C_MCR_RRF       (1u << 9)

#define LPI2C_MSR_TDF       (1u << 0)
#define LPI2C_MSR_RDF       (1u << 1)
#define LPI2C_MSR_EPF       (1u << 8)
#define LPI2C_MSR_SDF       (1u << 9)
#define LPI2C_MSR_NDF       (1u << 10)
#define LPI2C_MSR_ALF       (1u << 11)
#define LPI2C_MSR_FEF       (1u << 12)
#define LPI2C_MSR_ERR_MASK  (LPI2C_MSR_NDF | LPI2C_MSR_ALF | LPI2C_MSR_FEF)
#define LPI2C_MSR_W1C_MASK  (LPI2C_MSR_EPF | LPI2C_MSR_SDF | LPI2C_MSR_NDF)

#define LPI2C_MTDR_CMD_TX    (0u << 8)
#define LPI2C_MTDR_CMD_RX    (1u << 8)
#define LPI2C_MTDR_CMD_STOP  (2u << 8)
#define LPI2C_MTDR_CMD_START (4u << 8)

struct mcxw72_lpi2c_s
{
  struct i2c_master_s dev;
  uintptr_t           base;
  mutex_t             lock;
  bool                initialized;
};

static int mcxw72_lpi2c_transfer(struct i2c_master_s *dev,
                                 struct i2c_msg_s *msgs, int count);
#ifdef CONFIG_I2C_RESET
static int mcxw72_lpi2c_reset(struct i2c_master_s *dev);
#endif

static const struct i2c_ops_s g_lpi2c_ops =
{
  .transfer = mcxw72_lpi2c_transfer,
#ifdef CONFIG_I2C_RESET
  .reset    = mcxw72_lpi2c_reset,
#endif
};

static struct mcxw72_lpi2c_s g_lpi2c1_dev =
{
  .dev =
  {
    .ops = &g_lpi2c_ops,
  },
  .base = MCXW72_LPI2C1_BASE,
  .lock = NXMUTEX_INITIALIZER,
};

static int mcxw72_lpi2c_txcmd(uintptr_t base, uint32_t cmd)
{
  uint32_t timeout = 100000u;

  while (timeout--)
    {
      uint32_t msr = getreg32(base + LPI2C_MSR_OFF);
      if ((msr & LPI2C_MSR_ERR_MASK) != 0u)
        {
          return (msr & LPI2C_MSR_NDF) ? -ENXIO : -EIO;
        }

      uint32_t txcount = getreg32(base + LPI2C_MFSR_OFF) & 0x7u;
      if (txcount < 4u)
        {
          putreg32(cmd, base + LPI2C_MTDR_OFF);
          return OK;
        }
    }

  return -ETIMEDOUT;
}

static int mcxw72_lpi2c_rxbyte(uintptr_t base, uint8_t *out)
{
  uint32_t timeout = 100000u;

  while (timeout--)
    {
      uint32_t msr = getreg32(base + LPI2C_MSR_OFF);
      if ((msr & LPI2C_MSR_ERR_MASK) != 0u)
        {
          return (msr & LPI2C_MSR_NDF) ? -ENXIO : -EIO;
        }

      uint32_t rxcount = (getreg32(base + LPI2C_MFSR_OFF) >> 16) & 0xFFu;
      if (rxcount > 0u)
        {
          *out = (uint8_t)(getreg32(base + LPI2C_MRDR_OFF) & 0xFFu);
          return OK;
        }
    }

  return -ETIMEDOUT;
}

static void mcxw72_lpi2c_hw_init(uintptr_t base)
{
  putreg32(LPI2C_MCR_RST | LPI2C_MCR_RTF | LPI2C_MCR_RRF,
           base + LPI2C_MCR_OFF);
  putreg32(0u, base + LPI2C_MCR_OFF);

  putreg32(0u, base + LPI2C_MCFGR1_OFF);

  /* 6 MHz source clock (96 MHz FIRC / 16) -> ~100 kHz standard mode:
   * CLKLO=29 (5.0 us), CLKHI=27 (4.67 us), SETHOLD=14, DATAVD=12
   */

  putreg32((12u << 24) | (14u << 16) | (27u << 8) | 29u,
           base + LPI2C_MCCR0_OFF);
  putreg32(0u, base + LPI2C_MFCR_OFF);
  putreg32(LPI2C_MSR_W1C_MASK, base + LPI2C_MSR_OFF);
  putreg32(LPI2C_MCR_MEN, base + LPI2C_MCR_OFF);
}

static int mcxw72_lpi2c_transfer(struct i2c_master_s *dev,
                                 struct i2c_msg_s *msgs, int count)
{
  struct mcxw72_lpi2c_s *priv = (struct mcxw72_lpi2c_s *)dev;
  uintptr_t base = priv->base;
  bool issued_stop = false;
  int ret = OK;
  int i;

  if (msgs == NULL || count <= 0)
    {
      return -EINVAL;
    }

  nxmutex_lock(&priv->lock);

  /* Clear sticky status flags & flush FIFOs */

  putreg32(LPI2C_MCR_MEN | LPI2C_MCR_RTF | LPI2C_MCR_RRF,
           base + LPI2C_MCR_OFF);
  putreg32(LPI2C_MCR_MEN, base + LPI2C_MCR_OFF);
  putreg32(LPI2C_MSR_W1C_MASK, base + LPI2C_MSR_OFF);

  for (i = 0; i < count; i++)
    {
      struct i2c_msg_s *msg = &msgs[i];
      bool is_read = ((msg->flags & I2C_M_READ) != 0u);
      bool send_stop = ((msg->flags & I2C_M_NOSTOP) == 0u) &&
                       (i == count - 1 ||
                        (msgs[i + 1].flags & I2C_M_NOSTART) == 0u);

      if ((msg->flags & I2C_M_NOSTART) == 0u)
        {
          uint32_t addr_byte = (((uint32_t)msg->addr & 0x7Fu) << 1) |
                               (is_read ? 1u : 0u);
          ret = mcxw72_lpi2c_txcmd(base, LPI2C_MTDR_CMD_START | addr_byte);
          if (ret < 0)
            {
              break;
            }
        }

      if (is_read)
        {
          size_t rem = msg->length;
          size_t off = 0;

          while (rem > 0)
            {
              size_t chunk = (rem > 256u) ? 256u : rem;
              size_t j;

              ret = mcxw72_lpi2c_txcmd(base,
                                       LPI2C_MTDR_CMD_RX |
                                       (uint32_t)(chunk - 1u));
              if (ret < 0)
                {
                  break;
                }

              if (send_stop && rem == chunk)
                {
                  ret = mcxw72_lpi2c_txcmd(base, LPI2C_MTDR_CMD_STOP);
                  if (ret < 0)
                    {
                      break;
                    }
                  issued_stop = true;
                  send_stop = false;
                }

              for (j = 0; j < chunk; j++)
                {
                  ret = mcxw72_lpi2c_rxbyte(base, &msg->buffer[off + j]);
                  if (ret < 0)
                    {
                      break;
                    }
                }

              if (ret < 0)
                {
                  break;
                }

              off += chunk;
              rem -= chunk;
            }
        }
      else
        {
          size_t j;
          for (j = 0; j < msg->length; j++)
            {
              ret = mcxw72_lpi2c_txcmd(base,
                                       LPI2C_MTDR_CMD_TX | msg->buffer[j]);
              if (ret < 0)
                {
                  break;
                }
            }

          if (ret == OK && send_stop)
            {
              ret = mcxw72_lpi2c_txcmd(base, LPI2C_MTDR_CMD_STOP);
              if (ret == OK)
                {
                  issued_stop = true;
                }
            }
        }

      if (ret < 0)
        {
          break;
        }
    }

  /* Wait for TX FIFO drain and STOP completion (SDF), using explicit done flag */

  if (ret == OK)
    {
      uint32_t timeout = 100000u;
      bool completed = false;

      while (timeout > 0u)
        {
          uint32_t msr = getreg32(base + LPI2C_MSR_OFF);
          if ((msr & LPI2C_MSR_ERR_MASK) != 0u)
            {
              ret = (msr & LPI2C_MSR_NDF) ? -ENXIO : -EIO;
              break;
            }

          bool tx_empty = ((getreg32(base + LPI2C_MFSR_OFF) & 0x7u) == 0u);
          bool stop_ok  = (!issued_stop || ((msr & LPI2C_MSR_SDF) != 0u));
          if (tx_empty && stop_ok)
            {
              completed = true;
              break;
            }

          timeout--;
        }

      if (ret == OK && !completed)
        {
          ret = -ETIMEDOUT;
        }
    }

  if (ret < 0)
    {
      /* Recover controller on NACK/timeout/error */

      mcxw72_lpi2c_hw_init(base);
    }

  nxmutex_unlock(&priv->lock);
  return ret;
}

#ifdef CONFIG_I2C_RESET
static int mcxw72_lpi2c_reset(struct i2c_master_s *dev)
{
  struct mcxw72_lpi2c_s *priv = (struct mcxw72_lpi2c_s *)dev;
  nxmutex_lock(&priv->lock);
  mcxw72_lpi2c_hw_init(priv->base);
  nxmutex_unlock(&priv->lock);
  return OK;
}
#endif

struct i2c_master_s *mcxw72_i2cbus_initialize(int port)
{
  struct mcxw72_lpi2c_s *priv;

  if (port != 1)
    {
      return NULL;
    }

  priv = &g_lpi2c1_dev;
  if (priv->initialized)
    {
      return &priv->dev;
    }

  /* Enable PORTB clock; configure PTB4 (LPI2C1_SDA) & PTB5 (LPI2C1_SCL) ALT4 + Pull-Up */

  mcxw72_mrcc_enable(MCXW72_MRCC_PORTB_OFF);
  uint32_t i2c_pcr = MCXW72_PORT_PCR_MUX(4u) | MCXW72_PORT_PCR_PE |
                     MCXW72_PORT_PCR_PS | MCXW72_PORT_PCR_ODE;
  mcxw72_port_set_pcr(MCXW72_PORTB_BASE, 4u, i2c_pcr);
  mcxw72_port_set_pcr(MCXW72_PORTB_BASE, 5u, i2c_pcr);

  /* LPI2C1 clock = FIRC (96 MHz) / 16 = 6 MHz */

  mcxw72_mrcc_config(MCXW72_MRCC_LPI2C1_OFF, MCXW72_MRCC_SRC_FRO192M, 15u);

  mcxw72_lpi2c_hw_init(priv->base);
  priv->initialized = true;
  return &priv->dev;
}

#endif /* CONFIG_MCXW72_LPI2C1 */
