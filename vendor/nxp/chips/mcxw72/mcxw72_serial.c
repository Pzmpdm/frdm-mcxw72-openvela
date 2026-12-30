/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_serial.c
 *
 * Interrupt-driven LPUART driver for NXP MCXW727C (LPUART1 console on
 * PTC2 RX / PTC3 TX, ALT3, 96 MHz functional clock = FRO192M / 2).
 ****************************************************************************/

#include <nuttx/config.h>

#include <sys/types.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <errno.h>

#include <nuttx/irq.h>
#include <nuttx/arch.h>
#include <nuttx/serial/serial.h>

#include <arch/irq.h>
#include <arch/board/board.h>

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "mcxw72_clock.h"

#define MCXW72_LPUART_CLK_HZ 96000000u

#ifdef CONFIG_MCXW72_LPUART1

struct mcxw72_lpuart_s
{
  uintptr_t base;
  uint32_t  baud;
  uint32_t  irq;
  uint32_t  mrcc_off;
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

static char g_lpuart1_rxbuf[CONFIG_LPUART1_RXBUFSIZE];
static char g_lpuart1_txbuf[CONFIG_LPUART1_TXBUFSIZE];

static struct mcxw72_lpuart_s g_lpuart1_priv =
{
  .base     = MCXW72_LPUART1_BASE,
  .baud     = CONFIG_LPUART1_BAUD,
  .irq      = MCXW72_IRQ_LPUART1,
  .mrcc_off = MCXW72_MRCC_LPUART1_OFF,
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

static void mcxw72_lpuart_configure(uintptr_t base, uint32_t baud)
{
  uint32_t sbr;

  /* Software reset LPUART */

  putreg32(MCXW72_LPUART_GLOBAL_RST, base + MCXW72_LPUART_GLOBAL_OFF);
  putreg32(0u, base + MCXW72_LPUART_GLOBAL_OFF);

  /* OSR = 15 (16x oversampling): SBR = round(clk / (16 * baud)) */

  if (baud == 0u)
    {
      baud = 115200u;
    }

  sbr = (MCXW72_LPUART_CLK_HZ + (8u * baud)) / (16u * baud);
  if (sbr == 0u)
    {
      sbr = 1u;
    }
  else if (sbr > MCXW72_LPUART_BAUD_SBR_MASK)
    {
      sbr = MCXW72_LPUART_BAUD_SBR_MASK;
    }

  putreg32(MCXW72_LPUART_BAUD_OSR(15u) | sbr, base + MCXW72_LPUART_BAUD_OFF);
  putreg32(MCXW72_LPUART_FIFO_TXFE | MCXW72_LPUART_FIFO_RXFE,
           base + MCXW72_LPUART_FIFO_OFF);
  putreg32(MCXW72_LPUART_STAT_ERR_MASK, base + MCXW72_LPUART_STAT_OFF);
  putreg32(MCXW72_LPUART_CTRL_TE | MCXW72_LPUART_CTRL_RE,
           base + MCXW72_LPUART_CTRL_OFF);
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

      if ((stat & MCXW72_LPUART_STAT_RDRF) != 0u)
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

  mcxw72_lpuart_configure(priv->base, priv->baud);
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
  return -ENOTTY;
}

static int mcxw72_lpuart_receive(struct uart_dev_s *dev,
                                 unsigned int *status)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;
  uint32_t data = getreg32(priv->base + MCXW72_LPUART_DATA_OFF);

  *status = data >> 8;
  return (int)(data & 0xffu);
}

static void mcxw72_lpuart_rxint(struct uart_dev_s *dev, bool enable)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;
  irqstate_t flags = enter_critical_section();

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

  leave_critical_section(flags);
}

static bool mcxw72_lpuart_rxavailable(struct uart_dev_s *dev)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;
  return (getreg32(priv->base + MCXW72_LPUART_STAT_OFF) &
          MCXW72_LPUART_STAT_RDRF) != 0u;
}

static void mcxw72_lpuart_send(struct uart_dev_s *dev, int ch)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;
  putreg32((uint32_t)(ch & 0xff), priv->base + MCXW72_LPUART_DATA_OFF);
}

static void mcxw72_lpuart_txint(struct uart_dev_s *dev, bool enable)
{
  struct mcxw72_lpuart_s *priv = (struct mcxw72_lpuart_s *)dev->priv;
  irqstate_t flags = enter_critical_section();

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

  leave_critical_section(flags);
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

#endif /* CONFIG_MCXW72_LPUART1 */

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
  mcxw72_lpuart_configure(MCXW72_LPUART1_BASE, CONFIG_LPUART1_BAUD);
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
