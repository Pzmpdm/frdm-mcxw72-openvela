/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_rtc.c
 *
 * NXP MCXW727C 32.768 kHz Real-Time Clock driver (/dev/rtc0, 0x4002C000,
 * IRQ 32 Alarm / IRQ 33 Seconds).
 *
 * Hardware details (MCXW727C PERI_RTC.h & nxp_mcxw7x_common.dtsi):
 *   - Lives in VBAT/32k domain clocked from CCM32K 32.768 kHz OSC32K.
 *   - Preserves running TSR across soft/WDOG resets when SR.TIF == 0 and
 *     SR.TCE == 1 (retention).
 *   - Double-reads TSR until consecutive reads agree to avoid 32 kHz ripple.
 *   - Alarm uses TAR (IRQ 32, SR.TAF, IER.TAIE). Writing TAR clears TAF.
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include <nuttx/arch.h>
#include <nuttx/irq.h>
#include <nuttx/timers/rtc.h>
#include <arch/irq.h>

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "mcxw72_rtc.h"

#ifdef CONFIG_MCXW72_RTC

/* RTC Register Offsets (MCXW727C PERI_RTC.h) */

#define RTC_TSR_OFF         0x00u
#define RTC_TPR_OFF         0x04u
#define RTC_TAR_OFF         0x08u
#define RTC_TCR_OFF         0x0Cu
#define RTC_CR_OFF          0x10u
#define RTC_SR_OFF          0x14u
#define RTC_LR_OFF          0x18u
#define RTC_IER_OFF         0x1Cu

#define RTC_CR_SWR          (1u << 0)
#define RTC_SR_TIF          (1u << 0)
#define RTC_SR_TOF          (1u << 1)
#define RTC_SR_TAF          (1u << 2)
#define RTC_SR_TCE          (1u << 4)
#define RTC_IER_TIIE        (1u << 0)
#define RTC_IER_TOIE        (1u << 1)
#define RTC_IER_TAIE        (1u << 2)

#define CCM32K_OSC32K_CTRL  (MCXW72_CCM32K_BASE + 0x08u)
#define CCM32K_STATUS       (MCXW72_CCM32K_BASE + 0x0Cu)
#define CCM32K_CGC32K       (MCXW72_CCM32K_BASE + 0x1Cu)

/****************************************************************************
 * Public Data (required by NuttX kernel clock_initialize when CONFIG_RTC=y)
 ****************************************************************************/

volatile bool g_rtc_enabled = false;

/****************************************************************************
 * Private Types & Data
 ****************************************************************************/

struct mcxw72_rtc_dev_s
{
  const struct rtc_ops_s *ops;
  uintptr_t               base;
  bool                    time_set;
#ifdef CONFIG_RTC_ALARM
  bool                    alarm_active;
  uint32_t                alarm_secs;
  rtc_alarm_callback_t    alarm_cb;
  FAR void               *alarm_priv;
#endif
};

static int mcxw72_rtc_read_tsr(uintptr_t base, uint32_t *out_secs)
{
  uint32_t a;
  uint32_t b;
  int guard;

  if (out_secs == NULL)
    {
      return -EINVAL;
    }

  /* Double-read TSR until two consecutive reads match (32.768 kHz ripple) */

  a = getreg32(base + RTC_TSR_OFF);
  for (guard = 0; guard < 32; guard++)
    {
      b = getreg32(base + RTC_TSR_OFF);
      if (a == b)
        {
          *out_secs = a;
          return OK;
        }
      a = b;
    }

  return -ETIMEDOUT;
}

static void mcxw72_rtc_write_tsr(uintptr_t base, uint32_t secs)
{
  irqstate_t flags = up_irq_save();

  /* Disable counter (TCE=0) before updating TPR/TSR per NXP RTC RM */

  modifyreg32(base + RTC_SR_OFF, RTC_SR_TCE, 0u);
  putreg32(0u, base + RTC_TPR_OFF);
  putreg32(secs, base + RTC_TSR_OFF);
  modifyreg32(base + RTC_SR_OFF, 0u, RTC_SR_TCE);

  up_irq_restore(flags);
}

static void mcxw72_rtc_ensure_hw_ready(uintptr_t base)
{
  uint32_t sr;

  /* Ensure 32.768 kHz clock domain is active */

  if ((getreg32(CCM32K_STATUS) & 0x3u) == 0u)
    {
      modifyreg32(CCM32K_OSC32K_CTRL, 0u, 1u);
    }

  modifyreg32(CCM32K_CGC32K, 0u, 0x3Fu);

  sr = getreg32(base + RTC_SR_OFF);
  if ((sr & (RTC_SR_TIF | RTC_SR_TOF)) != 0u)
    {
      /* Cold VBAT boot or overflow: clear SWR if stuck, leave TIF=1 and
       * TCE=0 untouched until RTC_SET_TIME explicitly initializes the clock.
       * This preserves true VBAT hardware validity semantics across warm
       * resets and power cycles without any arbitrary epoch threshold.
       */

      modifyreg32(base + RTC_CR_OFF, RTC_CR_SWR, 0u);
    }
  else if ((sr & RTC_SR_TCE) == 0u)
    {
      modifyreg32(base + RTC_SR_OFF, 0u, RTC_SR_TCE);
    }

  /* Mask all RTC interrupt sources on init: MCXW727C resets IER to 0x7
   * (TIIE|TOIE|TAIE) in VBAT, so leaving TIIE=1 while TIF=1 on cold boot
   * causes an immediate IRQ 32 storm when up_enable_irq() runs.
   */

  modifyreg32(base + RTC_IER_OFF,
              RTC_IER_TIIE | RTC_IER_TOIE | RTC_IER_TAIE, 0u);
}

#ifdef CONFIG_RTC_DRIVER

static int  mcxw72_rtc_rdtime(FAR struct rtc_lowerhalf_s *lower,
                              FAR struct rtc_time *rtctime);
static int  mcxw72_rtc_settime(FAR struct rtc_lowerhalf_s *lower,
                               FAR const struct rtc_time *rtctime);
static bool mcxw72_rtc_havesettime(FAR struct rtc_lowerhalf_s *lower);
#ifdef CONFIG_RTC_ALARM
static int  mcxw72_rtc_setalarm(FAR struct rtc_lowerhalf_s *lower,
                                FAR const struct lower_setalarm_s *alarminfo);
static int  mcxw72_rtc_setrelative(FAR struct rtc_lowerhalf_s *lower,
                                   FAR const struct lower_setrelative_s *alarminfo);
static int  mcxw72_rtc_cancelalarm(FAR struct rtc_lowerhalf_s *lower,
                                   int alarmid);
static int  mcxw72_rtc_rdalarm(FAR struct rtc_lowerhalf_s *lower,
                               FAR struct lower_rdalarm_s *alarminfo);
#endif

static const struct rtc_ops_s g_rtc_ops =
{
  .rdtime      = mcxw72_rtc_rdtime,
  .settime     = mcxw72_rtc_settime,
  .havesettime = mcxw72_rtc_havesettime,
#ifdef CONFIG_RTC_ALARM
  .setalarm    = mcxw72_rtc_setalarm,
  .setrelative = mcxw72_rtc_setrelative,
  .cancelalarm = mcxw72_rtc_cancelalarm,
  .rdalarm     = mcxw72_rtc_rdalarm,
#endif
};

static struct mcxw72_rtc_dev_s g_rtc0_dev =
{
  .ops      = &g_rtc_ops,
  .base     = MCXW72_RTC_BASE,
  .time_set = false,
};

#ifdef CONFIG_RTC_ALARM
static int mcxw72_rtc_alarm_isr(int irq, void *context, void *arg)
{
  struct mcxw72_rtc_dev_s *priv = (struct mcxw72_rtc_dev_s *)arg;
  uint32_t sr = getreg32(priv->base + RTC_SR_OFF);
  UNUSED(irq);
  UNUSED(context);

  if ((sr & (RTC_SR_TIF | RTC_SR_TOF)) != 0u)
    {
      /* Defensively mask invalid/overflow sources to prevent IRQ 32 storm */

      modifyreg32(priv->base + RTC_IER_OFF,
                  RTC_IER_TIIE | RTC_IER_TOIE, 0u);
    }

  if ((sr & RTC_SR_TAF) != 0u)
    {
      rtc_alarm_callback_t cb = priv->alarm_cb;
      FAR void *cb_priv = priv->alarm_priv;

      /* Disable TAIE and write TAR to clear TAF per NXP RTC RM */

      modifyreg32(priv->base + RTC_IER_OFF, RTC_IER_TAIE, 0u);
      putreg32(0u, priv->base + RTC_TAR_OFF);
      priv->alarm_active = false;
      priv->alarm_cb     = NULL;
      priv->alarm_priv   = NULL;

      if (cb != NULL)
        {
          cb(cb_priv, 0);
        }
    }

  return OK;
}
#endif

static int mcxw72_rtc_rdtime(FAR struct rtc_lowerhalf_s *lower,
                             FAR struct rtc_time *rtctime)
{
  struct mcxw72_rtc_dev_s *priv = (struct mcxw72_rtc_dev_s *)lower;
  uint32_t raw_secs = 0u;
  time_t secs;
  int ret;

  if (rtctime == NULL)
    {
      return -EINVAL;
    }

  ret = mcxw72_rtc_read_tsr(priv->base, &raw_secs);
  if (ret < 0)
    {
      return ret;
    }

  secs = (time_t)raw_secs;
  if (gmtime_r(&secs, (FAR struct tm *)rtctime) == NULL)
    {
      return -EINVAL;
    }

  return OK;
}

static int mcxw72_rtc_settime(FAR struct rtc_lowerhalf_s *lower,
                              FAR const struct rtc_time *rtctime)
{
  struct mcxw72_rtc_dev_s *priv = (struct mcxw72_rtc_dev_s *)lower;
  struct tm tm_copy;
  time_t secs;

  if (rtctime == NULL)
    {
      return -EINVAL;
    }

  memcpy(&tm_copy, rtctime, sizeof(tm_copy));
  secs = timegm(&tm_copy);
  if (secs <= 0 || (uint64_t)secs > 0xFFFFFFFFull)
    {
      return -EINVAL;
    }

  mcxw72_rtc_write_tsr(priv->base, (uint32_t)secs);
  priv->time_set = true;
  return OK;
}

static bool mcxw72_rtc_havesettime(FAR struct rtc_lowerhalf_s *lower)
{
  struct mcxw72_rtc_dev_s *priv = (struct mcxw72_rtc_dev_s *)lower;
  uint32_t sr = getreg32(priv->base + RTC_SR_OFF);

  /* Hardware-native VBAT validity: TIF==0, TOF==0, and TCE==1 */

  return ((sr & (RTC_SR_TIF | RTC_SR_TOF | RTC_SR_TCE)) == RTC_SR_TCE);
}

#ifdef CONFIG_RTC_ALARM
static int mcxw72_rtc_program_alarm_locked(struct mcxw72_rtc_dev_s *priv,
                                           uint32_t target_secs,
                                           rtc_alarm_callback_t cb,
                                           FAR void *cb_priv,
                                           bool *fire_now)
{
  uint32_t now_after = 0u;
  uint32_t sr;
  int ret;

  *fire_now = false;
  if (target_secs == 0u)
    {
      return -EINVAL;
    }

  modifyreg32(priv->base + RTC_IER_OFF, RTC_IER_TAIE, 0u);
  putreg32(target_secs, priv->base + RTC_TAR_OFF);
  priv->alarm_secs   = target_secs;
  priv->alarm_cb     = cb;
  priv->alarm_priv   = cb_priv;
  priv->alarm_active = true;
  modifyreg32(priv->base + RTC_IER_OFF, 0u, RTC_IER_TAIE);

  /* Post-programming boundary check (M-03):
   * Because the 32.768 kHz RTC counter runs asynchronously to the CPU,
   * TSR may have reached or passed target_secs right before TAR latched
   * (clearing TAF). If TSR >= target_secs while TAF == 0, handle the
   * already-reached deadline deterministically instead of waiting 136 years.
   */

  ret = mcxw72_rtc_read_tsr(priv->base, &now_after);
  if (ret < 0)
    {
      /* R2-M03: Never leave an alarm armed when post-TAR TSR stability cannot
       * be confirmed; disarm hardware/callback state and propagate error.
       */

      modifyreg32(priv->base + RTC_IER_OFF, RTC_IER_TAIE, 0u);
      putreg32(0u, priv->base + RTC_TAR_OFF);
      priv->alarm_active = false;
      priv->alarm_cb     = NULL;
      priv->alarm_priv   = NULL;
      return ret;
    }

  sr = getreg32(priv->base + RTC_SR_OFF);
  if (now_after >= target_secs && (sr & RTC_SR_TAF) == 0u)
    {
      modifyreg32(priv->base + RTC_IER_OFF, RTC_IER_TAIE, 0u);
      putreg32(0u, priv->base + RTC_TAR_OFF);
      priv->alarm_active = false;
      priv->alarm_cb     = NULL;
      priv->alarm_priv   = NULL;
      *fire_now = true;
    }

  return OK;
}

static int mcxw72_rtc_setalarm(FAR struct rtc_lowerhalf_s *lower,
                               FAR const struct lower_setalarm_s *alarminfo)
{
  struct mcxw72_rtc_dev_s *priv = (struct mcxw72_rtc_dev_s *)lower;
  struct tm tm_copy;
  time_t target;
  uint32_t now = 0u;
  irqstate_t flags;
  bool fire_now = false;
  int ret;

  if (alarminfo == NULL || alarminfo->id != 0)
    {
      return -EINVAL;
    }

  memcpy(&tm_copy, &alarminfo->time, sizeof(tm_copy));
  target = timegm(&tm_copy);
  if (target <= 0 || (uint64_t)target > 0xFFFFFFFFull)
    {
      return -EINVAL;
    }

  flags = up_irq_save();
  if ((getreg32(priv->base + RTC_SR_OFF) &
       (RTC_SR_TIF | RTC_SR_TOF | RTC_SR_TCE)) != RTC_SR_TCE)
    {
      up_irq_restore(flags);
      return -EINVAL;
    }

  ret = mcxw72_rtc_read_tsr(priv->base, &now);
  if (ret < 0)
    {
      up_irq_restore(flags);
      return ret;
    }

  if ((uint64_t)target <= (uint64_t)now)
    {
      up_irq_restore(flags);
      return -EINVAL;
    }

  ret = mcxw72_rtc_program_alarm_locked(priv, (uint32_t)target,
                                        alarminfo->cb, alarminfo->priv,
                                        &fire_now);
  up_irq_restore(flags);

  if (ret == OK && fire_now && alarminfo->cb != NULL)
    {
      alarminfo->cb(alarminfo->priv, 0);
    }

  return ret;
}

static int mcxw72_rtc_setrelative(FAR struct rtc_lowerhalf_s *lower,
                                  FAR const struct lower_setrelative_s *alarminfo)
{
  struct mcxw72_rtc_dev_s *priv = (struct mcxw72_rtc_dev_s *)lower;
  uint32_t now = 0u;
  uint64_t target;
  irqstate_t flags;
  bool fire_now = false;
  int ret;

  if (alarminfo == NULL || alarminfo->id != 0 || alarminfo->reltime <= 0)
    {
      return -EINVAL;
    }

  flags = up_irq_save();
  if ((getreg32(priv->base + RTC_SR_OFF) &
       (RTC_SR_TIF | RTC_SR_TOF | RTC_SR_TCE)) != RTC_SR_TCE)
    {
      up_irq_restore(flags);
      return -EINVAL;
    }

  ret = mcxw72_rtc_read_tsr(priv->base, &now);
  if (ret < 0)
    {
      up_irq_restore(flags);
      return ret;
    }

  target = (uint64_t)now + (uint64_t)alarminfo->reltime;
  if (target > 0xFFFFFFFFull)
    {
      up_irq_restore(flags);
      return -EINVAL;
    }

  ret = mcxw72_rtc_program_alarm_locked(priv, (uint32_t)target,
                                        alarminfo->cb, alarminfo->priv,
                                        &fire_now);
  up_irq_restore(flags);

  if (ret == OK && fire_now && alarminfo->cb != NULL)
    {
      alarminfo->cb(alarminfo->priv, 0);
    }

  return ret;
}

static int mcxw72_rtc_cancelalarm(FAR struct rtc_lowerhalf_s *lower,
                                  int alarmid)
{
  struct mcxw72_rtc_dev_s *priv = (struct mcxw72_rtc_dev_s *)lower;
  irqstate_t flags;

  if (alarmid != 0)
    {
      return -EINVAL;
    }

  flags = up_irq_save();
  modifyreg32(priv->base + RTC_IER_OFF, RTC_IER_TAIE, 0u);
  putreg32(0u, priv->base + RTC_TAR_OFF);
  priv->alarm_active = false;
  priv->alarm_cb     = NULL;
  priv->alarm_priv   = NULL;
  up_irq_restore(flags);
  return OK;
}

static int mcxw72_rtc_rdalarm(FAR struct rtc_lowerhalf_s *lower,
                              FAR struct lower_rdalarm_s *alarminfo)
{
  struct mcxw72_rtc_dev_s *priv = (struct mcxw72_rtc_dev_s *)lower;
  irqstate_t flags;
  time_t secs;

  if (alarminfo == NULL || alarminfo->id != 0 || alarminfo->time == NULL)
    {
      return -EINVAL;
    }

  flags = up_irq_save();
  secs = (time_t)priv->alarm_secs;
  up_irq_restore(flags);
  if (gmtime_r(&secs, (FAR struct tm *)alarminfo->time) == NULL)
    {
      return -EINVAL;
    }

  return OK;
}
#endif /* CONFIG_RTC_ALARM */

int mcxw72_rtc_register(int minor)
{
  int ret;

  if (minor != 0)
    {
      return -EINVAL;
    }

  mcxw72_rtc_ensure_hw_ready(g_rtc0_dev.base);

#ifdef CONFIG_RTC_ALARM
  ret = irq_attach(MCXW72_IRQ_RTC_ALARM, mcxw72_rtc_alarm_isr, &g_rtc0_dev);
  if (ret < 0)
    {
      return ret;
    }

  up_enable_irq(MCXW72_IRQ_RTC_ALARM);
#endif

  ret = rtc_initialize(minor, (FAR struct rtc_lowerhalf_s *)&g_rtc0_dev);
  if (ret < 0)
    {
#ifdef CONFIG_RTC_ALARM
      up_disable_irq(MCXW72_IRQ_RTC_ALARM);
      irq_detach(MCXW72_IRQ_RTC_ALARM);
#endif
      return ret;
    }

  return OK;
}

#endif /* CONFIG_RTC_DRIVER */

/****************************************************************************
 * NuttX Kernel RTC Interface
 ****************************************************************************/

int up_rtc_initialize(void)
{
  mcxw72_rtc_ensure_hw_ready(MCXW72_RTC_BASE);
  g_rtc_enabled = true;
  return OK;
}

time_t up_rtc_time(void)
{
  uint32_t secs = 0u;
  if (mcxw72_rtc_read_tsr(MCXW72_RTC_BASE, &secs) < 0)
    {
      return 0;
    }

  return (time_t)secs;
}

int up_rtc_settime(FAR const struct timespec *tp)
{
  if (tp == NULL || tp->tv_sec <= 0 || (uint64_t)tp->tv_sec > 0xFFFFFFFFull)
    {
      return -EINVAL;
    }

  mcxw72_rtc_write_tsr(MCXW72_RTC_BASE, (uint32_t)tp->tv_sec);
#ifdef CONFIG_RTC_DRIVER
  g_rtc0_dev.time_set = true;
#endif
  return OK;
}

#endif /* CONFIG_MCXW72_RTC */
