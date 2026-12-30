/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_lptmr.c
 *
 * NuttX / openvela Timer Lower-Half driver (/dev/timer0) for NXP MCXW727C
 * 32-bit LPTMR0 clocked from 32.768 kHz crystal (Y2, IRQ 34).
 ****************************************************************************/

#include <nuttx/config.h>

#include <stdint.h>
#include <stdbool.h>
#include <errno.h>
#include <debug.h>

#include <nuttx/arch.h>
#include <nuttx/irq.h>
#include <nuttx/timers/timer.h>
#include <arch/irq.h>

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "mcxw72_clock.h"
#include "mcxw72_lptmr.h"

#ifdef CONFIG_MCXW72_LPTMR0

#define LPTMR_CSR_OFF       0x00u
#define LPTMR_PSR_OFF       0x04u
#define LPTMR_CMR_OFF       0x08u
#define LPTMR_CNR_OFF       0x0Cu

#define LPTMR_CSR_TEN       (1u << 0)
#define LPTMR_CSR_TFC       (1u << 2)
#define LPTMR_CSR_TIE       (1u << 6)
#define LPTMR_CSR_TCF       (1u << 7)

#define LPTMR_PSR_PCS_32K   2u
#define LPTMR_PSR_PBYP      (1u << 2)

#define CCM32K_OSC32K_CTRL     (MCXW72_CCM32K_BASE + 0x08u)
#define CCM32K_STATUS          (MCXW72_CCM32K_BASE + 0x0Cu)
#define CCM32K_CGC32K          (MCXW72_CCM32K_BASE + 0x1Cu)
#define CCM32K_STAT_MASK       0x07u                   /* [2:0]: CLOCK_DET | FRO32K_ACTIVE | OSC32K_ACTIVE */
#define CCM32K_STAT_OSC32K_RDY ((1u << 0) | (1u << 2)) /* 0x05: OSC32K_ACTIVE | CLOCK_DET, FRO32K inactive */
#define MRCC_LPTMR0_OFF        0x440u

#define LPTMR_CLK_HZ        32768u
/* Max timeout fitting in uint32_t microseconds (~4294 s, well within 32-bit 32.768 kHz counter) */
#define LPTMR_MAX_USEC      0xFFFFFF00u

struct mcxw72_lptmr_s
{
  const struct timer_ops_s *ops;
  uintptr_t                 base;
  int                       irq;
  uint32_t                  timeout_us;
  tccb_t                    callback;
  void                     *arg;
  bool                      started;
};

static int  lptmr_start(struct timer_lowerhalf_s *lower);
static int  lptmr_stop(struct timer_lowerhalf_s *lower);
static int  lptmr_getstatus(struct timer_lowerhalf_s *lower,
                            struct timer_status_s *status);
static int  lptmr_settimeout(struct timer_lowerhalf_s *lower,
                             uint32_t timeout);
static void lptmr_setcallback(struct timer_lowerhalf_s *lower,
                              tccb_t callback, void *arg);
static int  lptmr_maxtimeout(struct timer_lowerhalf_s *lower,
                             uint32_t *maxtimeout);

static const struct timer_ops_s g_lptmr_ops =
{
  .start       = lptmr_start,
  .stop        = lptmr_stop,
  .getstatus   = lptmr_getstatus,
  .settimeout  = lptmr_settimeout,
  .setcallback = lptmr_setcallback,
  .maxtimeout  = lptmr_maxtimeout,
};

static struct mcxw72_lptmr_s g_lptmr0_dev =
{
  .ops        = &g_lptmr_ops,
  .base       = MCXW72_LPTMR0_BASE,
  .irq        = MCXW72_IRQ_LPTMR0,
  .timeout_us = 100000u,
};

static uint32_t lptmr_us_to_ticks(uint32_t us)
{
  uint64_t ticks = ((uint64_t)us * LPTMR_CLK_HZ + 500000ull) / 1000000ull;
  if (ticks < 1ull)
    {
      ticks = 1ull;
    }
  if (ticks > 0xFFFFFFFFull)
    {
      ticks = 0xFFFFFFFFull;
    }
  return (uint32_t)ticks;
}

static uint32_t lptmr_ticks_to_us(uint32_t ticks)
{
  uint64_t us = ((uint64_t)ticks * 1000000ull) / LPTMR_CLK_HZ;
  if (us > 0xFFFFFFFFull)
    {
      us = 0xFFFFFFFFull;
    }
  return (uint32_t)us;
}

static int lptmr_isr(int irq, void *context, void *arg)
{
  struct mcxw72_lptmr_s *priv = (struct mcxw72_lptmr_s *)arg;
  uint32_t csr = getreg32(priv->base + LPTMR_CSR_OFF);
  UNUSED(irq);
  UNUSED(context);

  if ((csr & LPTMR_CSR_TCF) != 0u)
    {
      /* W1C clear TCF */

      putreg32(csr, priv->base + LPTMR_CSR_OFF);

      if (priv->callback != NULL)
        {
          uint32_t next_interval = priv->timeout_us;
          bool reload = priv->callback(&next_interval, priv->arg);

          if (!reload)
            {
              putreg32(0u, priv->base + LPTMR_CSR_OFF);
              priv->started = false;
            }
          else if (next_interval != priv->timeout_us && next_interval > 0u)
            {
              if (next_interval > LPTMR_MAX_USEC)
                {
                  next_interval = LPTMR_MAX_USEC;
                }
              priv->timeout_us = next_interval;
              putreg32(0u, priv->base + LPTMR_CSR_OFF);
              putreg32(lptmr_us_to_ticks(next_interval),
                       priv->base + LPTMR_CMR_OFF);
              putreg32(LPTMR_CSR_TIE | LPTMR_CSR_TEN,
                       priv->base + LPTMR_CSR_OFF);
            }
        }
    }

  return OK;
}

static int lptmr_start(struct timer_lowerhalf_s *lower)
{
  struct mcxw72_lptmr_s *priv = (struct mcxw72_lptmr_s *)lower;
  irqstate_t flags = up_irq_save();

  putreg32(0u, priv->base + LPTMR_CSR_OFF);
  putreg32(LPTMR_PSR_PBYP | LPTMR_PSR_PCS_32K, priv->base + LPTMR_PSR_OFF);
  putreg32(lptmr_us_to_ticks(priv->timeout_us), priv->base + LPTMR_CMR_OFF);

  uint32_t csr = LPTMR_CSR_TEN;
  if (priv->callback != NULL)
    {
      csr |= LPTMR_CSR_TIE;
    }

  putreg32(csr, priv->base + LPTMR_CSR_OFF);
  priv->started = true;

  up_irq_restore(flags);
  return OK;
}

static int lptmr_stop(struct timer_lowerhalf_s *lower)
{
  struct mcxw72_lptmr_s *priv = (struct mcxw72_lptmr_s *)lower;
  irqstate_t flags = up_irq_save();

  putreg32(LPTMR_CSR_TCF, priv->base + LPTMR_CSR_OFF);
  putreg32(0u, priv->base + LPTMR_CSR_OFF);
  priv->started = false;

  up_irq_restore(flags);
  return OK;
}

static int lptmr_getstatus(struct timer_lowerhalf_s *lower,
                           struct timer_status_s *status)
{
  struct mcxw72_lptmr_s *priv = (struct mcxw72_lptmr_s *)lower;
  irqstate_t flags;

  if (status == NULL)
    {
      return -EINVAL;
    }

  flags = up_irq_save();

  status->flags   = 0u;
  if (priv->started)
    {
      status->flags |= TCFLAGS_ACTIVE;
    }
  if (priv->callback != NULL)
    {
      status->flags |= TCFLAGS_HANDLER;
    }

  status->timeout = priv->timeout_us;

  if (priv->started)
    {
      /* Write to CNR latches current counter value per NXP LPTMR RM */

      putreg32(0u, priv->base + LPTMR_CNR_OFF);
      uint32_t cnt = getreg32(priv->base + LPTMR_CNR_OFF);
      uint32_t cmr = getreg32(priv->base + LPTMR_CMR_OFF);
      uint32_t rem = (cmr > cnt) ? (cmr - cnt) : 0u;
      status->timeleft = lptmr_ticks_to_us(rem);
      if (status->timeleft > priv->timeout_us)
        {
          status->timeleft = priv->timeout_us;
        }
    }
  else
    {
      status->timeleft = priv->timeout_us;
    }

  up_irq_restore(flags);
  return OK;
}

static int lptmr_settimeout(struct timer_lowerhalf_s *lower,
                            uint32_t timeout)
{
  struct mcxw72_lptmr_s *priv = (struct mcxw72_lptmr_s *)lower;
  irqstate_t flags;

  if (timeout == 0u || timeout > LPTMR_MAX_USEC)
    {
      return -EINVAL;
    }

  flags = up_irq_save();
  priv->timeout_us = timeout;
  if (priv->started)
    {
      putreg32(0u, priv->base + LPTMR_CSR_OFF);
      putreg32(lptmr_us_to_ticks(timeout), priv->base + LPTMR_CMR_OFF);
      putreg32(LPTMR_CSR_TEN | (priv->callback ? LPTMR_CSR_TIE : 0u),
               priv->base + LPTMR_CSR_OFF);
    }
  up_irq_restore(flags);
  return OK;
}

static void lptmr_setcallback(struct timer_lowerhalf_s *lower,
                              tccb_t callback, void *arg)
{
  struct mcxw72_lptmr_s *priv = (struct mcxw72_lptmr_s *)lower;
  irqstate_t flags = up_irq_save();

  priv->callback = callback;
  priv->arg      = arg;

  if (priv->started)
    {
      if (callback != NULL)
        {
          modifyreg32(priv->base + LPTMR_CSR_OFF, 0u, LPTMR_CSR_TIE);
        }
      else
        {
          modifyreg32(priv->base + LPTMR_CSR_OFF, LPTMR_CSR_TIE, 0u);
        }
    }

  up_irq_restore(flags);
}

static int lptmr_maxtimeout(struct timer_lowerhalf_s *lower,
                            uint32_t *maxtimeout)
{
  UNUSED(lower);
  if (maxtimeout == NULL)
    {
      return -EINVAL;
    }

  *maxtimeout = LPTMR_MAX_USEC;
  return OK;
}

int mcxw72_lptmr_initialize(const char *devpath, int timer_id)
{
  struct mcxw72_lptmr_s *priv;
  uint32_t timeout = 2000000u;
  bool osc_ok = false;
  int ret;

  if (devpath == NULL || timer_id != 0)
    {
      return -EINVAL;
    }

  /* Enable 32.768 kHz oscillator (preserve factory XTAL load/trim bits!)
   * and ensure 32 kHz peripheral clock gates are enabled. */

  modifyreg32(CCM32K_OSC32K_CTRL, 0u, 1u);
  modifyreg32(CCM32K_CGC32K, 0u, 0x3Fu);
  while (timeout > 0u)
    {
      if ((getreg32(CCM32K_STATUS) & CCM32K_STAT_MASK) ==
          CCM32K_STAT_OSC32K_RDY)
        {
          osc_ok = true;
          break;
        }
      timeout--;
    }

  if (!osc_ok)
    {
      return -ETIMEDOUT;
    }

  mcxw72_mrcc_enable(MRCC_LPTMR0_OFF);

  priv = &g_lptmr0_dev;
  putreg32(0u, priv->base + LPTMR_CSR_OFF);

  ret = irq_attach(priv->irq, lptmr_isr, priv);
  if (ret < 0)
    {
      return ret;
    }

  up_enable_irq(priv->irq);

  if (timer_register(devpath, (struct timer_lowerhalf_s *)priv) == NULL)
    {
      up_disable_irq(priv->irq);
      irq_detach(priv->irq);
      return -EEXIST;
    }

  return OK;
}

#endif /* CONFIG_MCXW72_LPTMR0 */
