/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_lpspi.c
 *
 * LPSPI master driver for NXP MCXW727C (LPSPI1 connected to MX25R6435F on
 * PTB0=CS, PTB1=SIN, PTB2=SCK, PTB3=SOUT).
 *
 * Compatible with both real MCXW727C silicon (software GPIO CS on PTB0) and
 * Renode NXP_LPSPI + GenericSpiFlash (hardware PCS0 via TCR.CONT).
 ****************************************************************************/

#include <nuttx/config.h>

#include <stdint.h>
#include <stdbool.h>
#include <errno.h>
#include <debug.h>

#include <nuttx/mutex.h>
#include <nuttx/spi/spi.h>

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "mcxw72_clock.h"
#include "mcxw72_gpio.h"
#include "mcxw72_lpspi.h"

#ifdef CONFIG_MCXW72_LPSPI1

/* LPSPI Register Offsets */

#define LPSPI_CR_OFF        0x10u
#define LPSPI_SR_OFF        0x14u
#define LPSPI_CFGR1_OFF     0x24u
#define LPSPI_CCR_OFF       0x40u
#define LPSPI_FCR_OFF       0x58u
#define LPSPI_FSR_OFF       0x5Cu
#define LPSPI_TCR_OFF       0x60u
#define LPSPI_TDR_OFF       0x64u
#define LPSPI_RSR_OFF       0x70u
#define LPSPI_RDR_OFF       0x74u

#define LPSPI_CR_MEN        (1u << 0)
#define LPSPI_CR_RST        (1u << 1)
#define LPSPI_CR_RTF        (1u << 8)
#define LPSPI_CR_RRF        (1u << 9)

#define LPSPI_SR_TDF        (1u << 0)
#define LPSPI_SR_RDF        (1u << 1)
#define LPSPI_SR_MBF        (1u << 24)

#define LPSPI_CFGR1_MASTER  (1u << 0)
#define LPSPI_CFGR1_NOSTALL (1u << 3)

#define LPSPI_TCR_FRAMESZ(n)  (((uint32_t)(n) - 1u) & 0xFFFu)
#define LPSPI_TCR_RXMSK       (1u << 18)
#define LPSPI_TCR_TXMSK       (1u << 19)
#define LPSPI_TCR_CONT        (1u << 21)
#define LPSPI_TCR_PCS(p)      (((uint32_t)(p) & 0x3u) << 24)
#define LPSPI_TCR_CPHA        (1u << 30)
#define LPSPI_TCR_CPOL        (1u << 31)

#define LPSPI_SR_W1C_MASK     0x3F00u

#define LPSPI1_SRC_CLK_HZ   16000000u /* FIRC (96 MHz) / 6 */

struct mcxw72_lpspi_s
{
  struct spi_dev_s spidev;
  uintptr_t        base;
  mutex_t          lock;
  uint32_t         frequency;
  uint32_t         actual;
  uint8_t          mode;
  uint8_t          nbits;
  bool             initialized;
  bool             selected;
  bool             cont_started;
  bool             io_error;
};

static int      mcxw72_lpspi_lock(struct spi_dev_s *dev, bool lock);
static void     mcxw72_lpspi_select(struct spi_dev_s *dev, uint32_t devid,
                                    bool selected);
static uint32_t mcxw72_lpspi_setfrequency(struct spi_dev_s *dev,
                                          uint32_t frequency);
static void     mcxw72_lpspi_setmode(struct spi_dev_s *dev,
                                     enum spi_mode_e mode);
static void     mcxw72_lpspi_setbits(struct spi_dev_s *dev, int nbits);
static uint8_t  mcxw72_lpspi_status(struct spi_dev_s *dev, uint32_t devid);
static uint32_t mcxw72_lpspi_send(struct spi_dev_s *dev, uint32_t wd);
#ifdef CONFIG_SPI_EXCHANGE
static void     mcxw72_lpspi_exchange(struct spi_dev_s *dev,
                                      const void *txbuffer, void *rxbuffer,
                                      size_t nwords);
#else
static void     mcxw72_lpspi_sndblock(struct spi_dev_s *dev,
                                      const void *buffer, size_t nwords);
static void     mcxw72_lpspi_recvblock(struct spi_dev_s *dev,
                                       void *buffer, size_t nwords);
#endif

static const struct spi_ops_s g_lpspi_ops =
{
  .lock         = mcxw72_lpspi_lock,
  .select       = mcxw72_lpspi_select,
  .setfrequency = mcxw72_lpspi_setfrequency,
  .setmode      = mcxw72_lpspi_setmode,
  .setbits      = mcxw72_lpspi_setbits,
  .status       = mcxw72_lpspi_status,
  .send         = mcxw72_lpspi_send,
#ifdef CONFIG_SPI_EXCHANGE
  .exchange     = mcxw72_lpspi_exchange,
#else
  .sndblock     = mcxw72_lpspi_sndblock,
  .recvblock    = mcxw72_lpspi_recvblock,
#endif
};

static struct mcxw72_lpspi_s g_lpspi1_dev =
{
  .spidev =
  {
    .ops  = &g_lpspi_ops,
  },
  .base   = MCXW72_LPSPI1_BASE,
  .lock   = NXMUTEX_INITIALIZER,
  .nbits  = 8,
  .mode   = SPIDEV_MODE0,
};

static uint32_t mcxw72_lpspi_tcr_base(const struct mcxw72_lpspi_s *priv)
{
  uint32_t tcr = LPSPI_TCR_PCS(0u) | LPSPI_TCR_FRAMESZ(priv->nbits);

  if (priv->mode == SPIDEV_MODE1 || priv->mode == SPIDEV_MODE3)
    {
      tcr |= LPSPI_TCR_CPHA;
    }

  if (priv->mode == SPIDEV_MODE2 || priv->mode == SPIDEV_MODE3)
    {
      tcr |= LPSPI_TCR_CPOL;
    }

  return tcr;
}

static int mcxw72_lpspi_wait_idle(uintptr_t base)
{
  uint32_t timeout = 200000u;
  while ((getreg32(base + LPSPI_SR_OFF) & LPSPI_SR_MBF) != 0u)
    {
      if (--timeout == 0u)
        {
          return -ETIMEDOUT;
        }
    }

  return OK;
}

static void mcxw72_lpspi_recover(struct mcxw72_lpspi_s *priv)
{
  uint32_t prev_freq = priv->frequency;

  spierr("ERROR: LPSPI1 timeout/bus fault; resetting controller\n");
  putreg32(LPSPI_CR_RST | LPSPI_CR_RTF | LPSPI_CR_RRF,
           priv->base + LPSPI_CR_OFF);
  putreg32(0u, priv->base + LPSPI_CR_OFF);
  putreg32(LPSPI_CFGR1_MASTER | LPSPI_CFGR1_NOSTALL,
           priv->base + LPSPI_CFGR1_OFF);
  putreg32(0u, priv->base + LPSPI_FCR_OFF);
  putreg32(LPSPI_CR_MEN, priv->base + LPSPI_CR_OFF);

  /* Invalidate cached frequency and restore CCR clock divider */

  priv->frequency    = 0u;
  priv->actual       = 0u;
  priv->cont_started = false;
  priv->io_error     = true;

  if (prev_freq != 0u)
    {
      (void)mcxw72_lpspi_setfrequency(&priv->spidev, prev_freq);
    }
}

static int mcxw72_lpspi_lock(struct spi_dev_s *dev, bool lock)
{
  struct mcxw72_lpspi_s *priv = (struct mcxw72_lpspi_s *)dev;
  if (lock)
    {
      return nxmutex_lock(&priv->lock);
    }
  else
    {
      return nxmutex_unlock(&priv->lock);
    }
}

static void mcxw72_lpspi_select(struct spi_dev_s *dev, uint32_t devid,
                                bool selected)
{
  struct mcxw72_lpspi_s *priv = (struct mcxw72_lpspi_s *)dev;
  UNUSED(devid);

  if (selected)
    {
      /* Flush any stale RX FIFO bytes & W1C error flags before starting */

      modifyreg32(priv->base + LPSPI_CR_OFF, 0u, LPSPI_CR_RRF);
      putreg32(LPSPI_SR_W1C_MASK, priv->base + LPSPI_SR_OFF);

      /* Assert software CS (PTB0 low) and prepare continuous PCS0 frame */

      priv->io_error     = false;
      mcxw72_gpio_write(MCXW72_PORTB, 0u, false);
      priv->selected     = true;
      priv->cont_started = false;
    }
  else
    {
      /* End continuous hardware PCS0 frame per NXP LPSPI RM:
       * wait for TX FIFO empty, write TCR with CONT=0 | TXMSK | RXMSK (so no
       * phantom byte is shifted into RX FIFO), wait MBF=0, and flush RX/flags. */

      if (priv->cont_started)
        {
          uint32_t timeout = 200000u;
          bool tx_empty = false;

          while (timeout > 0u)
            {
              if ((getreg32(priv->base + LPSPI_FSR_OFF) & 0x7u) == 0u)
                {
                  tx_empty = true;
                  break;
                }
              timeout--;
            }

          if (tx_empty)
            {
              putreg32(mcxw72_lpspi_tcr_base(priv) |
                       LPSPI_TCR_TXMSK | LPSPI_TCR_RXMSK,
                       priv->base + LPSPI_TCR_OFF);
              if (mcxw72_lpspi_wait_idle(priv->base) < 0)
                {
                  mcxw72_lpspi_recover(priv);
                }
            }
          else
            {
              mcxw72_lpspi_recover(priv);
            }

          modifyreg32(priv->base + LPSPI_CR_OFF, 0u, LPSPI_CR_RRF);
          putreg32(LPSPI_SR_W1C_MASK, priv->base + LPSPI_SR_OFF);
          priv->cont_started = false;
        }

      /* Deassert software CS (PTB0 high) */

      mcxw72_gpio_write(MCXW72_PORTB, 0u, true);
      priv->selected = false;
    }
}

static uint32_t mcxw72_lpspi_setfrequency(struct spi_dev_s *dev,
                                          uint32_t frequency)
{
  struct mcxw72_lpspi_s *priv = (struct mcxw72_lpspi_s *)dev;
  uint32_t div;
  uint32_t sckdiv;

  if (frequency == 0u)
    {
      frequency = 4000000u;
    }

  if (frequency == priv->frequency)
    {
      return priv->actual;
    }

  div = (LPSPI1_SRC_CLK_HZ + frequency - 1u) / frequency;
  if (div < 2u)
    {
      div = 2u;
    }
  else if (div > 257u)
    {
      div = 257u;
    }

  sckdiv = div - 2u;

  /* CCR must be modified while MEN=0 on silicon */

  if (mcxw72_lpspi_wait_idle(priv->base) < 0)
    {
      mcxw72_lpspi_recover(priv);
      return priv->actual;
    }

  modifyreg32(priv->base + LPSPI_CR_OFF, LPSPI_CR_MEN, 0u);
  putreg32((sckdiv & 0xFFu) | (1u << 8) | (1u << 16) | (1u << 24),
           priv->base + LPSPI_CCR_OFF);
  modifyreg32(priv->base + LPSPI_CR_OFF, 0u, LPSPI_CR_MEN);

  priv->frequency = frequency;
  priv->actual    = LPSPI1_SRC_CLK_HZ / (sckdiv + 2u);
  return priv->actual;
}

static void mcxw72_lpspi_setmode(struct spi_dev_s *dev, enum spi_mode_e mode)
{
  struct mcxw72_lpspi_s *priv = (struct mcxw72_lpspi_s *)dev;
  priv->mode = (uint8_t)mode;
}

static void mcxw72_lpspi_setbits(struct spi_dev_s *dev, int nbits)
{
  struct mcxw72_lpspi_s *priv = (struct mcxw72_lpspi_s *)dev;
  if (nbits == 8)
    {
      priv->nbits = 8;
    }
  else
    {
      spierr("ERROR: LPSPI1 only supports 8-bit transfers (requested %d)\n",
             nbits);
    }
}

static uint8_t mcxw72_lpspi_status(struct spi_dev_s *dev, uint32_t devid)
{
  UNUSED(dev);
  UNUSED(devid);
  return 0;
}

static uint32_t mcxw72_lpspi_send(struct spi_dev_s *dev, uint32_t wd)
{
  struct mcxw72_lpspi_s *priv = (struct mcxw72_lpspi_s *)dev;
  uint32_t timeout;

  if (priv->io_error)
    {
      return 0xFFu;
    }

  if (priv->selected && !priv->cont_started)
    {
      putreg32(mcxw72_lpspi_tcr_base(priv) | LPSPI_TCR_CONT,
               priv->base + LPSPI_TCR_OFF);
      priv->cont_started = true;
    }
  else if (!priv->selected)
    {
      putreg32(mcxw72_lpspi_tcr_base(priv), priv->base + LPSPI_TCR_OFF);
    }

  timeout = 200000u;
  while ((getreg32(priv->base + LPSPI_SR_OFF) & LPSPI_SR_TDF) == 0u)
    {
      if (--timeout == 0u)
        {
          mcxw72_lpspi_recover(priv);
          return 0xFFu;
        }
    }

  putreg32(wd & 0xFFu, priv->base + LPSPI_TDR_OFF);

  timeout = 200000u;
  while ((getreg32(priv->base + LPSPI_SR_OFF) & LPSPI_SR_RDF) == 0u)
    {
      if (--timeout == 0u)
        {
          mcxw72_lpspi_recover(priv);
          return 0xFFu;
        }
    }

  return getreg32(priv->base + LPSPI_RDR_OFF) & 0xFFu;
}

#ifdef CONFIG_SPI_EXCHANGE
static void mcxw72_lpspi_exchange(struct spi_dev_s *dev,
                                  const void *txbuffer, void *rxbuffer,
                                  size_t nwords)
{
  const uint8_t *tx = (const uint8_t *)txbuffer;
  uint8_t *rx       = (uint8_t *)rxbuffer;
  size_t i;

  for (i = 0; i < nwords; i++)
    {
      uint32_t out = tx ? (uint32_t)tx[i] : 0xFFu;
      uint32_t in  = mcxw72_lpspi_send(dev, out);
      if (rx)
        {
          rx[i] = (uint8_t)(in & 0xFFu);
        }
    }
}
#else
static void mcxw72_lpspi_sndblock(struct spi_dev_s *dev,
                                  const void *buffer, size_t nwords)
{
  const uint8_t *tx = (const uint8_t *)buffer;
  size_t i;

  for (i = 0; i < nwords; i++)
    {
      (void)mcxw72_lpspi_send(dev, tx[i]);
    }
}

static void mcxw72_lpspi_recvblock(struct spi_dev_s *dev,
                                   void *buffer, size_t nwords)
{
  uint8_t *rx = (uint8_t *)buffer;
  size_t i;

  for (i = 0; i < nwords; i++)
    {
      rx[i] = (uint8_t)(mcxw72_lpspi_send(dev, 0xFFu) & 0xFFu);
    }
}
#endif

struct spi_dev_s *mcxw72_lpspibus_initialize(int bus)
{
  struct mcxw72_lpspi_s *priv;

  if (bus != 1)
    {
      return NULL;
    }

  priv = &g_lpspi1_dev;
  if (priv->initialized)
    {
      return &priv->spidev;
    }

  /* Configure PTB0 (CS GPIO high), PTB1 (SIN), PTB2 (SCK), PTB3 (SOUT) ALT2.
   * Do NOT touch PTB4/PTB5 (LPI2C1 for FXLS8964AF). */

  mcxw72_gpio_config_output(MCXW72_PORTB, 0u, true);
  mcxw72_mrcc_enable(MCXW72_MRCC_PORTB_OFF);

  uint32_t spi_pcr = MCXW72_PORT_PCR_MUX(2u) | MCXW72_PORT_PCR_PE |
                     MCXW72_PORT_PCR_PS | MCXW72_PORT_PCR_DSE;
  mcxw72_port_set_pcr(MCXW72_PORTB_BASE, 1u, spi_pcr);
  mcxw72_port_set_pcr(MCXW72_PORTB_BASE, 2u, spi_pcr);
  mcxw72_port_set_pcr(MCXW72_PORTB_BASE, 3u, spi_pcr);

  /* Enable LPSPI1 functional clock = FRO192M / 6 = 32 MHz */

  mcxw72_mrcc_config(MCXW72_MRCC_LPSPI1_OFF, MCXW72_MRCC_SRC_FRO192M, 5u);

  /* Software reset & configure master mode */

  putreg32(LPSPI_CR_RST | LPSPI_CR_RTF | LPSPI_CR_RRF,
           priv->base + LPSPI_CR_OFF);
  putreg32(0u, priv->base + LPSPI_CR_OFF);
  putreg32(LPSPI_CFGR1_MASTER | LPSPI_CFGR1_NOSTALL,
           priv->base + LPSPI_CFGR1_OFF);
  putreg32(0u, priv->base + LPSPI_FCR_OFF);
  putreg32(LPSPI_CR_MEN, priv->base + LPSPI_CR_OFF);

  mcxw72_lpspi_setfrequency(&priv->spidev, 4000000u);
  priv->initialized = true;
  return &priv->spidev;
}

#endif /* CONFIG_MCXW72_LPSPI1 */
