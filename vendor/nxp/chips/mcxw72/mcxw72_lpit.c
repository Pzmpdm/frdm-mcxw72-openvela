/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_lpit.c
 *
 * NuttX / openvela Timer Lower-Half driver (/dev/timer1) for NXP MCXW727C
 * LPIT0 Channel 0 (0x4002F000, MRCC 0x0BC, IRQ 36, 48 MHz FIRC/2).
 * Completely independent from LPTMR0 (/dev/timer0, IRQ 34).
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <nuttx/arch.h>
#include <nuttx/irq.h>
#include <nuttx/timers/timer.h>
#include <arch/irq.h>

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "mcxw72_clock.h"
#include "mcxw72_lpit.h"

#ifdef CONFIG_MCXW72_LPIT0

/* LPIT0 Register Offsets (MCXW727C PERI_LPIT.h) */

#define LPIT_MCR_OFF        0x08u
#define LPIT_MSR_OFF        0x0Cu
#define LPIT_MIER_OFF       0x10u
#define LPIT_SETTEN_OFF     0x14u
#define LPIT_CLRTEN_OFF     0x18u
#define LPIT_TVAL0_OFF      0x20u
#define LPIT_CVAL0_OFF      0x24u
#define LPIT_TCTRL0_OFF     0x28u

#define LPIT_MCR_M_CEN      (1u << 0)
#define LPIT_MCR_SW_RST     (1u << 1)
#define LPIT_MCR_DBG_EN     (1u << 3)
#define LPIT_MSR_TIF0       (1u << 0)
#define LPIT_MIER_TIE0      (1u << 0)
#define LPIT_TCTRL_T_EN     (1u << 0)

/* 96 MHz FIRC / 2 = 48 MHz => 48 ticks/us; max 32-bit timeout = 89,478,485 us */

#define LPIT_CLK_HZ         48000000u
#define LPIT_TICKS_PER_US   48u
#define LPIT_MAX_USEC       89478485u

struct mcxw72_lpit_s
{
  const struct timer_ops_s *ops;
  uintptr_t                 base;
  int                       irq;
  uint32_t                  timeout_us;
  tccb_t                    callback;
  void                     *arg;
  bool                      started;
};

static int  lpit_start(struct timer_lowerhalf_s *lower);
static int  lpit_stop(struct timer_lowerhalf_s *lower);
static int  lpit_getstatus(struct timer_lowerhalf_s *lower,
                           struct timer_status_s *status);
static int  lpit_settimeout(struct timer_lowerhalf_s *lower,
                            uint32_t timeout);
static void lpit_setcallback(struct timer_lowerhalf_s *lower,
                             tccb_t callback, void *arg);
static int  lpit_maxtimeout(struct timer_lowerhalf_s *lower,
                            uint32_t *maxtimeout);

static const struct timer_ops_s g_lpit_ops =
{
  .start       = lpit_start,
  .stop        = lpit_stop,
  .getstatus   = lpit_getstatus,
  .settimeout  = lpit_settimeout,
  .setcallback = lpit_setcallback,
  .maxtimeout  = lpit_maxtimeout,
};

static struct mcxw72_lpit_s g_lpit0_ch0 =
{
  .ops        = &g_lpit_ops,
  .base       = MCXW72_LPIT0_BASE,
  .irq        = MCXW72_IRQ_LPIT0,
  .timeout_us = 100000u,
};

static uint32_t lpit_us_to_tval(uint32_t us)
{
  uint64_t ticks = (uint64_t)us * LPIT_TICKS_PER_US;
  if (ticks < 2ull)
    {
      ticks = 2ull;
    }
  if (ticks > 0xFFFFFFFFull)
    {
      ticks = 0xFFFFFFFFull;
    }

  /* LPIT periodic countdown reloads from TVAL -> period is (TVAL + 1) ticks */

  return (uint32_t)(ticks - 1ull);
}

static int lpit_isr(int irq, void *context, void *arg)
{
  struct mcxw72_lpit_s *priv = (struct mcxw72_lpit_s *)arg;
  uint32_t msr = getreg32(priv->base + LPIT_MSR_OFF);
  UNUSED(irq);
  UNUSED(context);

  if ((msr & LPIT_MSR_TIF0) != 0u)
    {
      /* W1C clear TIF0 */

      putreg32(LPIT_MSR_TIF0, priv->base + LPIT_MSR_OFF);

      if (priv->callback != NULL)
        {
          uint32_t next_interval = priv->timeout_us;
          bool reload = priv->callback(&next_interval, priv->arg);

          if (!reload)
            {
              putreg32(0u, priv->base + LPIT_TCTRL0_OFF);
              modifyreg32(priv->base + LPIT_MIER_OFF, LPIT_MIER_TIE0, 0u);
              priv->started = false;
            }
          else if (next_interval != priv->timeout_us && next_interval > 0u)
            {
              if (next_interval > LPIT_MAX_USEC)
                {
                  next_interval = LPIT_MAX_USEC;
                }
              priv->timeout_us = next_interval;
              putreg32(0u, priv->base + LPIT_TCTRL0_OFF);
              putreg32(LPIT_MSR_TIF0, priv->base + LPIT_MSR_OFF);
              putreg32(lpit_us_to_tval(next_interval),
                       priv->base + LPIT_TVAL0_OFF);
              putreg32(LPIT_TCTRL_T_EN, priv->base + LPIT_TCTRL0_OFF);
            }
        }
    }

  return OK;
}

static int lpit_start(struct timer_lowerhalf_s *lower)
{
  struct mcxw72_lpit_s *priv = (struct mcxw72_lpit_s *)lower;
  irqstate_t flags = up_irq_save();

  putreg32(0u, priv->base + LPIT_TCTRL0_OFF);
  putreg32(LPIT_MSR_TIF0, priv->base + LPIT_MSR_OFF);
  putreg32(lpit_us_to_tval(priv->timeout_us), priv->base + LPIT_TVAL0_OFF);

  if (priv->callback != NULL)
    {
      modifyreg32(priv->base + LPIT_MIER_OFF, 0u, LPIT_MIER_TIE0);
    }
  else
    {
      modifyreg32(priv->base + LPIT_MIER_OFF, LPIT_MIER_TIE0, 0u);
    }

  putreg32(LPIT_TCTRL_T_EN, priv->base + LPIT_TCTRL0_OFF);
  priv->started = true;

  up_irq_restore(flags);
  return OK;
}

static int lpit_stop(struct timer_lowerhalf_s *lower)
{
  struct mcxw72_lpit_s *priv = (struct mcxw72_lpit_s *)lower;
  irqstate_t flags = up_irq_save();

  putreg32(0u, priv->base + LPIT_TCTRL0_OFF);
  modifyreg32(priv->base + LPIT_MIER_OFF, LPIT_MIER_TIE0, 0u);
  putreg32(LPIT_MSR_TIF0, priv->base + LPIT_MSR_OFF);
  priv->started = false;

  up_irq_restore(flags);
  return OK;
}

static int lpit_getstatus(struct timer_lowerhalf_s *lower,
                          struct timer_status_s *status)
{
  struct mcxw72_lpit_s *priv = (struct mcxw72_lpit_s *)lower;
  irqstate_t flags;

  if (status == NULL)
    {
      return -EINVAL;
    }

  flags = up_irq_save();
  status->flags   = (priv->started ? TCFLAGS_ACTIVE : 0u) |
                    (priv->callback != NULL ? TCFLAGS_HANDLER : 0u);
  status->timeout = priv->timeout_us;

  if (priv->started)
    {
      uint32_t cval = getreg32(priv->base + LPIT_CVAL0_OFF);
      uint32_t rem_us = cval / LPIT_TICKS_PER_US;
      status->timeleft = (rem_us > priv->timeout_us) ? priv->timeout_us : rem_us;
    }
  else
    {
      status->timeleft = priv->timeout_us;
    }

  up_irq_restore(flags);
  return OK;
}

static int lpit_settimeout(struct timer_lowerhalf_s *lower,
                           uint32_t timeout)
{
  struct mcxw72_lpit_s *priv = (struct mcxw72_lpit_s *)lower;
  irqstate_t flags;

  if (timeout == 0u || timeout > LPIT_MAX_USEC)
    {
      return -EINVAL;
    }

  flags = up_irq_save();
  priv->timeout_us = timeout;
  if (priv->started)
    {
      putreg32(0u, priv->base + LPIT_TCTRL0_OFF);
      putreg32(LPIT_MSR_TIF0, priv->base + LPIT_MSR_OFF);
      putreg32(lpit_us_to_tval(timeout), priv->base + LPIT_TVAL0_OFF);
      putreg32(LPIT_TCTRL_T_EN, priv->base + LPIT_TCTRL0_OFF);
    }
  up_irq_restore(flags);
  return OK;
}

static void lpit_setcallback(struct timer_lowerhalf_s *lower,
                             tccb_t callback, void *arg)
{
  struct mcxw72_lpit_s *priv = (struct mcxw72_lpit_s *)lower;
  irqstate_t flags = up_irq_save();

  priv->callback = callback;
  priv->arg      = arg;

  if (priv->started)
    {
      if (callback != NULL)
        {
          putreg32(LPIT_MSR_TIF0, priv->base + LPIT_MSR_OFF);
          modifyreg32(priv->base + LPIT_MIER_OFF, 0u, LPIT_MIER_TIE0);
        }
      else
        {
          modifyreg32(priv->base + LPIT_MIER_OFF, LPIT_MIER_TIE0, 0u);
        }
    }

  up_irq_restore(flags);
}

static int lpit_maxtimeout(struct timer_lowerhalf_s *lower,
                           uint32_t *maxtimeout)
{
  UNUSED(lower);
  if (maxtimeout == NULL)
    {
      return -EINVAL;
    }

  *maxtimeout = LPIT_MAX_USEC;
  return OK;
}

static bool g_lpit0_registered = false;

int mcxw72_lpit_initialize(const char *devpath, int channel)
{
  struct mcxw72_lpit_s *priv;
  int ret;
  int sync;

  if (devpath == NULL || channel != 0)
    {
      return -EINVAL;
    }

  if (g_lpit0_registered)
    {
      return -EEXIST;
    }

  /* Clock LPIT0 from FIRC (96 MHz) / 2 = 48 MHz */

  mcxw72_mrcc_config(MCXW72_MRCC_LPIT0_OFF, MCXW72_MRCC_SRC_FRO192M, 1u);

  priv = &g_lpit0_ch0;

  /* Software-reset LPIT0 and enable module clock (M_CEN=1, DBG_EN=0).
   * Read back MCR to ensure async clock-domain sync after clearing SW_RST.
   */

  putreg32(LPIT_MCR_SW_RST, priv->base + LPIT_MCR_OFF);
  putreg32(LPIT_MCR_M_CEN, priv->base + LPIT_MCR_OFF);
  for (sync = 0; sync < 16; sync++)
    {
      (void)getreg32(priv->base + LPIT_MCR_OFF);
    }

  putreg32(0u, priv->base + LPIT_TCTRL0_OFF);
  putreg32(0u, priv->base + LPIT_MIER_OFF);
  putreg32(0xFu, priv->base + LPIT_MSR_OFF);

  ret = irq_attach(priv->irq, lpit_isr, priv);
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

  g_lpit0_registered = true;
  return OK;
}

#endif /* CONFIG_MCXW72_LPIT0 */
