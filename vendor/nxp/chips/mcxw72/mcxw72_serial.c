/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_serial.c
 *
 * Interrupt-driven LPUART driver for NXP MCXW727C:
 *   - LPUART1 (/dev/console & /dev/ttyS0): PTC2 RX / PTC3 TX (ALT3, IRQ 45)
 *   - LPUART0 (/dev/ttyS1, optional)     : PTA16 RX / PTA17 TX (ALT6, IRQ 44)
 * Functional clock: 96 MHz FIRC / 1.
 ****************************************************************************/

#include <nuttx/config.h>

#include <sys/types.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <errno.h>
#include <termios.h>

#include <nuttx/irq.h>
#include <nuttx/arch.h>
#include <nuttx/serial/serial.h>

#include <arch/irq.h>
#include <arch/board/board.h>

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "mcxw72_clock.h"
#include "mcxw72_serial.h"

#define MCXW72_LPUART_CLK_HZ        96000000u
#define MCXW72_LPUART_CTRL_RSRC     (1u << 5)
#define MCXW72_LPUART_CTRL_LOOPS    (1u << 7)

#if defined(CONFIG_MCXW72_LPUART1) || defined(CONFIG_MCXW72_LPUART0)

struct mcxw72_lpuart_s
{
  uintptr_t base;
  uint32_t  baud;
  uint32_t  irq;
  uint32_t  mrcc_off;
  bool      loopback;
  bool      has_rx_peek;
  uint32_t  rx_peek_data;
  bool      last_rx_cr;
};

static int  mcxw72_lpuart_setup(struct uart_dev_s *dev);
static void mcxw72_lpuart_shutdown(struct uart_dev_s *dev);
static int  mcxw72_lpuart_attach(struct uart_dev_s *dev);
static void mcxw72_lpuart_detach(struct uart_dev_s *dev);
static int  mcxw72_lpuart_ioctl(struct file *filep, int cmd,
                                unsigned long arg);
static int  mcxw72_lpuart_receive(struct uart_dev_s *dev,
                                  unsigned int *status);
static void mcxw72_lpuart_rxint(struct uart_dev_s *dev, bool enable);
static bool mcxw72_lpuart_rxavailable(struct uart_dev_s *dev);
static void mcxw72_lpuart_send(struct uart_dev_s *dev, int ch);
static void mcxw72_lpuart_txint(struct uart_dev_s *dev, bool enable);
static bool mcxw72_lpuart_txready(struct uart_dev_s *dev);
static bool mcxw72_lpuart_txempty(struct uart_dev_s *dev);

static const struct uart_ops_s g_lpuart_ops =
{
  .setup       = mcxw72_lpuart_setup,
  .shutdown    = mcxw72_lpuart_shutdown,
  .attach      = mcxw72_lpuart_attach,
  .detach      = mcxw72_lpuart_detach,
  .ioctl       = mcxw72_lpuart_ioctl,
  .receive     = mcxw72_lpuart_receive,
  .rxint       = mcxw72_lpuart_rxint,
  .rxavailable = mcxw72_lpuart_rxavailable,
  .send        = mcxw72_lpuart_send,
  .txint       = mcxw72_lpuart_txint,
  .txready     = mcxw72_lpuart_txready,
  .txempty     = mcxw72_lpuart_txempty,
};

#ifdef CONFIG_MCXW72_LPUART1
static char g_lpuart1_rxbuf[CONFIG_LPUART1_RXBUFSIZE];
static char g_lpuart1_txbuf[CONFIG_LPUART1_TXBUFSIZE];

static struct mcxw72_lpuart_s g_lpuart1_priv =
{
  .base     = MCXW72_LPUART1_BASE,
  .baud     = CONFIG_LPUART1_BAUD,
  .irq      = MCXW72_IRQ_LPUART1,
  .mrcc_off = MCXW72_MRCC_LPUART1_OFF,
  .loopback = false,
};

static uart_dev_t g_lpuart1_dev =
{
  .isconsole = true,
  .recv      =
  {
    .size    = CONFIG_LPUART1_RXBUFSIZE,
    .buffer  = g_lpuart1_rxbuf,
  },
  .xmit      =
  {
    .size    = CONFIG_LPUART1_TXBUFSIZE,
    .buffer  = g_lpuart1_txbuf,
  },
  .ops       = &g_lpuart_ops,
  .priv      = &g_lpuart1_priv,
};
#endif

#ifdef CONFIG_MCXW72_LPUART0
#ifndef CONFIG_LPUART0_BAUD
#  define CONFIG_LPUART0_BAUD 115200
#endif
#ifndef CONFIG_LPUART0_RXBUFSIZE
#  define CONFIG_LPUART0_RXBUFSIZE 256
#endif
#ifndef CONFIG_LPUART0_TXBUFSIZE
#  define CONFIG_LPUART0_TXBUFSIZE 256
#endif

static char g_lpuart0_rxbuf[CONFIG_LPUART0_RXBUFSIZE];
static char g_lpuart0_txbuf[CONFIG_LPUART0_TXBUFSIZE];

static struct mcxw72_lpuart_s g_lpuart0_priv =
{
  .base     = MCXW72_LPUART0_BASE,
  .baud     = CONFIG_LPUART0_BAUD,
  .irq      = MCXW72_IRQ_LPUART0,
  .mrcc_off = MCXW72_MRCC_LPUART0_OFF,
  .loopback = false,
};

static uart_dev_t g_lpuart0_dev =
{
  .isconsole = false,
  .recv      =
  {
    .size    = CONFIG_LPUART0_RXBUFSIZE,
    .buffer  = g_lpuart0_rxbuf,
  },
  .xmit      =
  {
    .size    = CONFIG_LPUART0_TXBUFSIZE,
    .buffer  = g_lpuart0_txbuf,
  },
  .ops       = &g_lpuart_ops,
  .priv      = &g_lpuart0_priv,
};
#endif

/* Compute optimal NXP LPUART OSR (3..31, i.e., 4x..32x) and SBR (1..8191)
 * for MCXW72_LPUART_CLK_HZ (96 MHz), enforcing the exact <= 2.5% bound:
 *   |clk - baud * D| / (baud * D) <= 1 / 40   <=>   40 * |clk - baud * D| <= baud * D
 * Compares rational relative errors exactly without intermediate truncation
 * across both floor and ceil SBR candidates for every OSR, preferring higher
 * OSR on exact ties. Returns OK and fills *out_baud_reg, or -EINVAL.
 */

static int mcxw72_lpuart_calc_baud(uint32_t baud, uint32_t *out_baud_reg)
{
  const uint64_t clk = (uint64_t)MCXW72_LPUART_CLK_HZ;
  uint32_t best_osr = 0u;
  uint32_t best_sbr = 0u;
  uint64_t best_num = 0ull;
  uint64_t best_den = 0ull;
  bool found = false;
  uint32_t osr;

  if (baud < 1200u || baud > 3000000u || out_baud_reg == NULL)
    {
      return -EINVAL;
    }

  /* Search highest OSR first so exact ties prefer higher oversampling ratio */

  for (osr = 31u; osr >= 3u; osr--)
    {
      uint64_t mult = (uint64_t)(osr + 1u);
      uint64_t step = mult * (uint64_t)baud;
      uint64_t base_sbr = clk / step;
      uint64_t cands[2];
      int ci;

      cands[0] = base_sbr;
      cands[1] = base_sbr + 1ull;

      for (ci = 0; ci < 2; ci++)
        {
          uint64_t sbr = cands[ci];
          uint64_t prod;
          uint64_t num;

          if (sbr < 1ull || sbr > (uint64_t)MCXW72_LPUART_BAUD_SBR_MASK)
            {
              continue;
            }

          prod = step * sbr;
          num = (clk >= prod) ? (clk - prod) : (prod - clk);

          /* Exact <= 2.5% acceptance bound (zero truncation) */

          if (40ull * num > prod)
            {
              continue;
            }

          /* Because 40 * |clk - prod| <= prod => prod <= (40/39) * clk
           * (~98,461,538.46 < 1e8) and num <= prod / 40 < 2.5e6,
           * num * best_den < 2.5e14 << UINT64_MAX.
           */

          if (!found || (num * best_den < best_num * prod))
            {
              found = true;
              best_num = num;
              best_den = prod;
              best_osr = osr;
              best_sbr = (uint32_t)sbr;
              if (num == 0ull)
                {
                  goto done;
                }
            }
        }
    }

done:
  if (!found)
    {
      return -EINVAL;
    }

  *out_baud_reg = MCXW72_LPUART_BAUD_OSR(best_osr) |
                  (best_sbr & MCXW72_LPUART_BAUD_SBR_MASK);
  if (best_osr <= 6u)
    {
      /* NXP LPUART RM: BOTHEDGE required when OSR is 3..6 (4x..7x) */

      *out_baud_reg |= MCXW72_LPUART_BAUD_BOTHEDGE;
    }

  return OK;
}

static void mcxw72_lpuart_configure_raw(uintptr_t base, uint32_t baud_reg,
                                        bool loopback)
{
  uint32_t ctrl;

  /* Software reset LPUART */

  putreg32(MCXW72_LPUART_GLOBAL_RST, base + MCXW72_LPUART_GLOBAL_OFF);
  putreg32(0u, base + MCXW72_LPUART_GLOBAL_OFF);

  putreg32(baud_reg, base + MCXW72_LPUART_BAUD_OFF);
  putreg32(MCXW72_LPUART_FIFO_TXFE | MCXW72_LPUART_FIFO_RXFE,
           base + MCXW72_LPUART_FIFO_OFF);
  putreg32(MCXW72_LPUART_STAT_ERR_MASK, base + MCXW72_LPUART_STAT_OFF);

  ctrl = MCXW72_LPUART_CTRL_TE | MCXW72_LPUART_CTRL_RE;
  if (loopback)
    {
      /* LOOPS=1, RSRC=0 routes TXD internally to RXD */

      ctrl |= MCXW72_LPUART_CTRL_LOOPS;
    }

  putreg32(ctrl, base + MCXW72_LPUART_CTRL_OFF);
}

static void mcxw72_lpuart_configure(uintptr_t base, uint32_t baud,
                                    bool loopback)
{
  uint32_t baud_reg = 0u;

  if (mcxw72_lpuart_calc_baud(baud, &baud_reg) != OK)
    {
      (void)mcxw72_lpuart_calc_baud(115200u, &baud_reg);
    }

  mcxw72_lpuart_configure_raw(base, baud_reg, loopback);
}

static int mcxw72_lpuart_interrupt(int irq, void *context, void *arg)
{
  struct uart_dev_s *dev = (struct uart_dev_s *)arg;
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;
  uint32_t stat;
  uint32_t ctrl;
  int passes = 0;

  for (passes = 0; passes < 64; passes++)
    {
      stat = getreg32(priv->base + MCXW72_LPUART_STAT_OFF);
      ctrl = getreg32(priv->base + MCXW72_LPUART_CTRL_OFF);

      if ((stat & MCXW72_LPUART_STAT_ERR_MASK) != 0u)
        {
          putreg32(stat & MCXW72_LPUART_STAT_ERR_MASK,
                   priv->base + MCXW72_LPUART_STAT_OFF);
        }

      bool handled = false;

      if (((stat & MCXW72_LPUART_STAT_RDRF) != 0u) || priv->has_rx_peek)
        {
          uart_recvchars(dev);
          handled = true;
        }

      if (((ctrl & MCXW72_LPUART_CTRL_TIE) != 0u) &&
          ((stat & MCXW72_LPUART_STAT_TDRE) != 0u))
        {
          uart_xmitchars(dev);
          handled = true;
        }

      if (!handled)
        {
          break;
        }
    }

  return OK;
}

static int mcxw72_lpuart_setup(struct uart_dev_s *dev)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;

  priv->has_rx_peek = false;
  priv->last_rx_cr  = false;
  mcxw72_lpuart_configure(priv->base, priv->baud, priv->loopback);
  return OK;
}

static void mcxw72_lpuart_shutdown(struct uart_dev_s *dev)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;

  putreg32(0u, priv->base + MCXW72_LPUART_CTRL_OFF);
}

static int mcxw72_lpuart_attach(struct uart_dev_s *dev)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;
  int ret;

  ret = irq_attach(priv->irq, mcxw72_lpuart_interrupt, dev);
  if (ret == OK)
    {
      up_enable_irq(priv->irq);
    }

  return ret;
}

static void mcxw72_lpuart_detach(struct uart_dev_s *dev)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;

  up_disable_irq(priv->irq);
  irq_detach(priv->irq);
}

static int mcxw72_lpuart_ioctl(struct file *filep, int cmd,
                               unsigned long arg)
{
#ifdef CONFIG_SERIAL_TERMIOS
  struct inode *inode = filep->f_inode;
  struct uart_dev_s *dev = inode->i_private;
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;

  switch (cmd)
    {
      case TCGETS:
        {
          struct termios *termiosp = (struct termios *)((uintptr_t)arg);
          if (termiosp == NULL)
            {
              return -EINVAL;
            }

          termiosp->c_cflag = CS8 | CREAD | CLOCAL;
          cfsetspeed(termiosp, (speed_t)priv->baud);
          return OK;
        }

      case TCSETS:
        {
          struct termios *termiosp = (struct termios *)((uintptr_t)arg);
          speed_t baud;
          uint32_t baud_reg = 0u;
          irqstate_t flags;
          uint32_t saved_ie;
          uint32_t tc_guard = 100000u;

          if (termiosp == NULL)
            {
              return -EINVAL;
            }

          /* Only 8N1 framing is implemented; reject unsupported modes */

          if (((termiosp->c_cflag & CSIZE) != CS8) ||
              ((termiosp->c_cflag & (PARENB | CSTOPB)) != 0u))
            {
              return -EINVAL;
            }

          baud = cfgetospeed(termiosp);
          if (baud == 0u)
            {
              baud = cfgetispeed(termiosp);
            }

          /* Validate achievable OSR/SBR within <= 2.5% before touching HW */

          if (mcxw72_lpuart_calc_baud((uint32_t)baud, &baud_reg) != OK)
            {
              return -EINVAL;
            }

          flags = up_irq_save();
          while (((getreg32(priv->base + MCXW72_LPUART_STAT_OFF) &
                   MCXW72_LPUART_STAT_TC) == 0u) && tc_guard > 0u)
            {
              tc_guard--;
            }

          if ((getreg32(priv->base + MCXW72_LPUART_STAT_OFF) &
               MCXW72_LPUART_STAT_TC) == 0u)
            {
              up_irq_restore(flags);
              return -ETIMEDOUT;
            }

          saved_ie = getreg32(priv->base + MCXW72_LPUART_CTRL_OFF) &
                     (MCXW72_LPUART_CTRL_RIE | MCXW72_LPUART_CTRL_TIE);
          priv->baud        = (uint32_t)baud;
          priv->has_rx_peek = false;
          priv->last_rx_cr  = false;
          mcxw72_lpuart_configure_raw(priv->base, baud_reg, priv->loopback);
          modifyreg32(priv->base + MCXW72_LPUART_CTRL_OFF, 0u, saved_ie);
          up_irq_restore(flags);
          return OK;
        }

      default:
        break;
    }
#else
  UNUSED(filep);
  UNUSED(cmd);
  UNUSED(arg);
#endif
  return -ENOTTY;
}

static int mcxw72_lpuart_receive(struct uart_dev_s *dev,
                                 unsigned int *status)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;
  uint32_t data;

  if (priv->has_rx_peek)
    {
      data = priv->rx_peek_data;
      priv->has_rx_peek = false;
    }
  else
    {
      data = getreg32(priv->base + MCXW72_LPUART_DATA_OFF);
    }

  *status = data >> 8;
  return (int)(data & 0xffu);
}

static void mcxw72_lpuart_rxint(struct uart_dev_s *dev, bool enable)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;
  irqstate_t flags = up_irq_save();

  if (enable)
    {
      modifyreg32(priv->base + MCXW72_LPUART_CTRL_OFF, 0u,
                  MCXW72_LPUART_CTRL_RIE);
    }
  else
    {
      modifyreg32(priv->base + MCXW72_LPUART_CTRL_OFF,
                  MCXW72_LPUART_CTRL_RIE, 0u);
    }

  up_irq_restore(flags);
}

static bool mcxw72_lpuart_rxavailable(struct uart_dev_s *dev)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;

  if (priv->has_rx_peek)
    {
      return true;
    }

  /* On interactive console with ICRNL enabled, collapse CRLF (\r\n) into a
   * single CR so serial terminals sending CRLF on Enter do not trigger a
   * duplicate empty NSH prompt. Raw mode (ICRNL==0) and non-console UARTs
   * (/dev/ttyS1) remain 100% 8-bit transparent.
   */

  while ((getreg32(priv->base + MCXW72_LPUART_STAT_OFF) &
          MCXW72_LPUART_STAT_RDRF) != 0u)
    {
      uint32_t data = getreg32(priv->base + MCXW72_LPUART_DATA_OFF);
      uint8_t ch = (uint8_t)(data & 0xffu);

      if (dev->isconsole && ((dev->tc_iflag & ICRNL) != 0u))
        {
          if (priv->last_rx_cr && ch == '\n')
            {
              priv->last_rx_cr = false;
              continue;
            }

          priv->last_rx_cr = (ch == '\r');
        }
      else
        {
          priv->last_rx_cr = false;
        }

      priv->rx_peek_data = data;
      priv->has_rx_peek  = true;
      return true;
    }

  return false;
}

static void mcxw72_lpuart_send(struct uart_dev_s *dev, int ch)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;
  putreg32((uint32_t)(ch & 0xff), priv->base + MCXW72_LPUART_DATA_OFF);
}

static void mcxw72_lpuart_txint(struct uart_dev_s *dev, bool enable)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;
  irqstate_t flags = up_irq_save();

  if (enable)
    {
      modifyreg32(priv->base + MCXW72_LPUART_CTRL_OFF, 0u,
                  MCXW72_LPUART_CTRL_TIE);
      uart_xmitchars(dev);
    }
  else
    {
      modifyreg32(priv->base + MCXW72_LPUART_CTRL_OFF,
                  MCXW72_LPUART_CTRL_TIE, 0u);
    }

  up_irq_restore(flags);
}

static bool mcxw72_lpuart_txready(struct uart_dev_s *dev)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;
  return (getreg32(priv->base + MCXW72_LPUART_STAT_OFF) &
          MCXW72_LPUART_STAT_TDRE) != 0u;
}

static bool mcxw72_lpuart_txempty(struct uart_dev_s *dev)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;
  return (getreg32(priv->base + MCXW72_LPUART_STAT_OFF) &
          MCXW72_LPUART_STAT_TC) != 0u;
}

#endif /* CONFIG_MCXW72_LPUART1 || CONFIG_MCXW72_LPUART0 */

#ifdef CONFIG_MCXW72_LPUART0
int mcxw72_lpuart0_set_loopback(bool enable)
{
  irqstate_t flags = up_irq_save();
  uint32_t orig_ctrl;
  uint32_t saved_te_re;
  uint32_t ctrl;
  uint32_t guard = 10000u;

  /* Per NXP LPUART RM, disable TE/RE before modifying LOOPS/RSRC */

  orig_ctrl = getreg32(MCXW72_LPUART0_BASE + MCXW72_LPUART_CTRL_OFF);
  saved_te_re = orig_ctrl & (MCXW72_LPUART_CTRL_TE | MCXW72_LPUART_CTRL_RE);
  if (saved_te_re != 0u)
    {
      putreg32(orig_ctrl & ~saved_te_re,
               MCXW72_LPUART0_BASE + MCXW72_LPUART_CTRL_OFF);
      while (((getreg32(MCXW72_LPUART0_BASE + MCXW72_LPUART_CTRL_OFF) &
               (MCXW72_LPUART_CTRL_TE | MCXW72_LPUART_CTRL_RE)) != 0u) &&
             guard > 0u)
        {
          guard--;
        }

      if ((getreg32(MCXW72_LPUART0_BASE + MCXW72_LPUART_CTRL_OFF) &
           (MCXW72_LPUART_CTRL_TE | MCXW72_LPUART_CTRL_RE)) != 0u)
        {
          putreg32(orig_ctrl, MCXW72_LPUART0_BASE + MCXW72_LPUART_CTRL_OFF);
          up_irq_restore(flags);
          return -ETIMEDOUT;
        }
    }

  g_lpuart0_priv.loopback = enable;
  ctrl = getreg32(MCXW72_LPUART0_BASE + MCXW72_LPUART_CTRL_OFF);
  ctrl &= ~(MCXW72_LPUART_CTRL_LOOPS | MCXW72_LPUART_CTRL_RSRC);
  if (enable)
    {
      ctrl |= MCXW72_LPUART_CTRL_LOOPS;
    }

  putreg32(ctrl, MCXW72_LPUART0_BASE + MCXW72_LPUART_CTRL_OFF);
  if (saved_te_re != 0u)
    {
      putreg32(ctrl | saved_te_re,
               MCXW72_LPUART0_BASE + MCXW72_LPUART_CTRL_OFF);
    }

  up_irq_restore(flags);
  return OK;
}

uint32_t mcxw72_lpuart0_get_baud_reg(void)
{
  return getreg32(MCXW72_LPUART0_BASE + MCXW72_LPUART_BAUD_OFF);
}
#endif

void mcxw72_lowsetup(void)
{
#ifdef CONFIG_MCXW72_LPUART1
  /* Enable PORTC clock & mux PTC2 (LPUART1_RX) / PTC3 (LPUART1_TX) as ALT3 */

  mcxw72_mrcc_enable(MCXW72_MRCC_PORTC_OFF);
  mcxw72_port_set_pcr(MCXW72_PORTC_BASE, 2u,
                      MCXW72_PORT_PCR_MUX(3u) | MCXW72_PORT_PCR_PE |
                      MCXW72_PORT_PCR_PS);
  mcxw72_port_set_pcr(MCXW72_PORTC_BASE, 3u,
                      MCXW72_PORT_PCR_MUX(3u));

  /* LPUART1 clock = FIRC (96 MHz) / 1 = 96 MHz */

  mcxw72_mrcc_config(MCXW72_MRCC_LPUART1_OFF, MCXW72_MRCC_SRC_FRO192M, 0u);
  mcxw72_lpuart_configure(MCXW72_LPUART1_BASE, CONFIG_LPUART1_BAUD, false);
#endif

#ifdef CONFIG_MCXW72_LPUART0
  /* Enable PORTA clock & mux PTA16 (LPUART0_RX) / PTA17 (LPUART0_TX) as ALT6 */

  mcxw72_mrcc_enable(MCXW72_MRCC_PORTA_OFF);
  mcxw72_port_set_pcr(MCXW72_PORTA_BASE, 16u,
                      MCXW72_PORT_PCR_MUX(6u) | MCXW72_PORT_PCR_PE |
                      MCXW72_PORT_PCR_PS);
  mcxw72_port_set_pcr(MCXW72_PORTA_BASE, 17u,
                      MCXW72_PORT_PCR_MUX(6u));

  /* LPUART0 clock = FIRC (96 MHz) / 1 = 96 MHz */

  mcxw72_mrcc_config(MCXW72_MRCC_LPUART0_OFF, MCXW72_MRCC_SRC_FRO192M, 0u);
  mcxw72_lpuart_configure(MCXW72_LPUART0_BASE, CONFIG_LPUART0_BAUD, false);
#endif
}

void arm_earlyserialinit(void)
{
#ifdef CONFIG_MCXW72_LPUART1
  mcxw72_lpuart_setup(&g_lpuart1_dev);
#endif
}

void arm_serialinit(void)
{
#ifdef CONFIG_MCXW72_LPUART1
  uart_register("/dev/console", &g_lpuart1_dev);
  uart_register("/dev/ttyS0", &g_lpuart1_dev);
#endif
#ifdef CONFIG_MCXW72_LPUART0
  uart_register("/dev/ttyS1", &g_lpuart0_dev);
#endif
}

void up_putc(int ch)
{
#ifdef CONFIG_MCXW72_LPUART1
  uint32_t timeout = 100000u;

  while (((getreg32(MCXW72_LPUART1_BASE + MCXW72_LPUART_STAT_OFF) &
           MCXW72_LPUART_STAT_TDRE) == 0u) && --timeout)
    {
    }

  putreg32((uint32_t)(ch & 0xff),
           MCXW72_LPUART1_BASE + MCXW72_LPUART_DATA_OFF);
#endif
}
