/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_wdog.c
 *
 * NXP MCXW727C WDOG0 shared WDOG32 helpers + NuttX Watchdog lower-half
 * driver (/dev/watchdog0).
 *
 * Clocking (MCXW727C nxp_mcxw727c.dtsi):
 *   CLK = 1 (32.768 kHz CCM32K), PRES = 1 (/256) => 128 Hz (7.8125 ms/tick)
 *   Valid timeout range: 10 ms .. 500,000 ms (TOVAL = 2 .. 64000 ticks).
 *
 * Safety invariants:
 *   - WDOG0 is disabled at early boot (mcxw72_wdog0_disable_early) and stays
 *     stopped until explicitly started via WDIOC_START.
 *   - UPDATE=1 and CMD32EN=1 are ALWAYS preserved so runtime reconfiguration
 *     (start / stop / settimeout) works cleanly without locking until reset.
 *   - DBG=0 pauses WDOG0 when halted under SWD debugger.
 *   - WDOG1 (0x4001B000) is NEVER accessed.
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <nuttx/irq.h>
#ifdef CONFIG_MCXW72_WDOG0
#  include <nuttx/timers/watchdog.h>
#endif

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "mcxw72_wdog.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define MCXW72_WDOG_SYNC_TIMEOUT  500000u
#define MCXW72_WDOG_CLK_HZ        128u      /* 32768 Hz / 256 */
#define MCXW72_WDOG_MIN_MS        10u
#define MCXW72_WDOG_MAX_MS        500000u   /* ~500 s (64000 ticks < 65535) */
#define MCXW72_WDOG_DEFAULT_MS    5000u

/* CCM32K registers to verify 32.768 kHz clock is enabled for WDOG0 CLK=1 */

#define MCXW72_CCM32K_FRO32K_CTRL (MCXW72_CCM32K_BASE + 0x00u)
#define MCXW72_CCM32K_OSC32K_CTRL (MCXW72_CCM32K_BASE + 0x08u)
#define MCXW72_CCM32K_STATUS      (MCXW72_CCM32K_BASE + 0x0Cu)
#define MCXW72_CCM32K_CGC32K      (MCXW72_CCM32K_BASE + 0x1Cu)

/****************************************************************************
 * Shared Low-Level WDOG32 Helpers (Always compiled for mcxw72_clock.c)
 ****************************************************************************/

int mcxw72_wdog32_reconfig(uintptr_t base, uint32_t cs_val,
                           uint16_t toval, uint16_t win)
{
  irqstate_t flags;
  uint32_t timeout;
  bool ok;

  /* Always preserve UPDATE=1 and CMD32EN=1; clear DBG so SWD halt pauses WDOG */

  cs_val |= MCXW72_WDOG_CS_UPDATE | MCXW72_WDOG_CS_CMD32EN;
  cs_val &= ~MCXW72_WDOG_CS_DBG;

  flags = up_irq_save();

  /* 1. Wait for any prior reconfiguration to complete (RCS == 1) */

  timeout = MCXW72_WDOG_SYNC_TIMEOUT;
  ok = false;
  while (timeout > 0u)
    {
      if ((getreg32(base + MCXW72_WDOG_CS_OFFSET) & MCXW72_WDOG_CS_RCS) != 0u)
        {
          ok = true;
          break;
        }
      timeout--;
    }

  if (!ok)
    {
      up_irq_restore(flags);
      return -ETIMEDOUT;
    }

  /* 2. Unlock WDOG32 (32-bit or 16-bit sequence per current CMD32EN) */

  if ((getreg32(base + MCXW72_WDOG_CS_OFFSET) & MCXW72_WDOG_CS_CMD32EN) != 0u)
    {
      putreg32(MCXW72_WDOG_UNLOCK_KEY, base + MCXW72_WDOG_CNT_OFFSET);
    }
  else
    {
      putreg32(0xC520u, base + MCXW72_WDOG_CNT_OFFSET);
      putreg32(0xD928u, base + MCXW72_WDOG_CNT_OFFSET);
    }

  /* 3. Wait for CS.ULK == 1 */

  timeout = MCXW72_WDOG_SYNC_TIMEOUT;
  ok = false;
  while (timeout > 0u)
    {
      if ((getreg32(base + MCXW72_WDOG_CS_OFFSET) & MCXW72_WDOG_CS_ULK) != 0u)
        {
          ok = true;
          break;
        }
      timeout--;
    }

  if (!ok)
    {
      up_irq_restore(flags);
      return -ETIMEDOUT;
    }

  /* 4. Write TOVAL and WIN BEFORE CS (writing CS commits & relocks WDOG32) */

  putreg32((uint32_t)toval, base + MCXW72_WDOG_TOVAL_OFFSET);
  putreg32((uint32_t)win, base + MCXW72_WDOG_WIN_OFFSET);
  putreg32(cs_val, base + MCXW72_WDOG_CS_OFFSET);

  /* 5. Wait for CS.RCS == 1 */

  timeout = MCXW72_WDOG_SYNC_TIMEOUT;
  ok = false;
  while (timeout > 0u)
    {
      if ((getreg32(base + MCXW72_WDOG_CS_OFFSET) & MCXW72_WDOG_CS_RCS) != 0u)
        {
          ok = true;
          break;
        }
      timeout--;
    }

  up_irq_restore(flags);

  if (!ok)
    {
      return -ETIMEDOUT;
    }

  if ((getreg32(base + MCXW72_WDOG_CS_OFFSET) & MCXW72_WDOG_CS_EN) !=
      (cs_val & MCXW72_WDOG_CS_EN))
    {
      return -EIO;
    }

  return OK;
}

void mcxw72_wdog32_refresh(uintptr_t base)
{
  irqstate_t flags = up_irq_save();

  if ((getreg32(base + MCXW72_WDOG_CS_OFFSET) & MCXW72_WDOG_CS_CMD32EN) != 0u)
    {
      putreg32(MCXW72_WDOG_REFRESH_KEY, base + MCXW72_WDOG_CNT_OFFSET);
    }
  else
    {
      putreg32(0xA602u, base + MCXW72_WDOG_CNT_OFFSET);
      putreg32(0xB480u, base + MCXW72_WDOG_CNT_OFFSET);
    }

  up_irq_restore(flags);
}

int mcxw72_wdog0_disable_early(void)
{
  uint32_t cs = getreg32(MCXW72_WDOG0_BASE + MCXW72_WDOG_CS_OFFSET);

  cs &= ~MCXW72_WDOG_CS_EN;
  cs |= MCXW72_WDOG_CS_UPDATE | MCXW72_WDOG_CS_CMD32EN;
  return mcxw72_wdog32_reconfig(MCXW72_WDOG0_BASE, cs, 0xFFFFu, 0u);
}

/****************************************************************************
 * NuttX Watchdog Lower-Half Driver (/dev/watchdog0)
 ****************************************************************************/

#ifdef CONFIG_MCXW72_WDOG0

struct mcxw72_wdog_dev_s
{
  const struct watchdog_ops_s *ops;
  uintptr_t                    base;
  uint32_t                     timeout_ms;
  uint16_t                     toval;
  bool                         started;
};

static int mcxw72_wdog_start(FAR struct watchdog_lowerhalf_s *lower);
static int mcxw72_wdog_stop(FAR struct watchdog_lowerhalf_s *lower);
static int mcxw72_wdog_keepalive(FAR struct watchdog_lowerhalf_s *lower);
static int mcxw72_wdog_getstatus(FAR struct watchdog_lowerhalf_s *lower,
                                 FAR struct watchdog_status_s *status);
static int mcxw72_wdog_settimeout(FAR struct watchdog_lowerhalf_s *lower,
                                  uint32_t timeout);

static const struct watchdog_ops_s g_wdog_ops =
{
  .start      = mcxw72_wdog_start,
  .stop       = mcxw72_wdog_stop,
  .keepalive  = mcxw72_wdog_keepalive,
  .getstatus  = mcxw72_wdog_getstatus,
  .settimeout = mcxw72_wdog_settimeout,
  .capture    = NULL,
  .ioctl      = NULL,
};

static struct mcxw72_wdog_dev_s g_wdog0_dev =
{
  .ops        = &g_wdog_ops,
  .base       = MCXW72_WDOG0_BASE,
  .timeout_ms = MCXW72_WDOG_DEFAULT_MS,
  .toval      = (uint16_t)((MCXW72_WDOG_DEFAULT_MS * MCXW72_WDOG_CLK_HZ + 500u) / 1000u),
  .started    = false,
};

static void mcxw72_wdog_ensure_32k_clk(void)
{
  /* Ensure 32.768 kHz clock domain (CCM32K) is active for WDOG0 CLK=1 */

  if ((getreg32(MCXW72_CCM32K_STATUS) & 0x3u) == 0u)
    {
      modifyreg32(MCXW72_CCM32K_OSC32K_CTRL, 0u, 1u);
    }

  modifyreg32(MCXW72_CCM32K_CGC32K, 0u, 0x3Fu);
}

static uint16_t mcxw72_wdog_ms_to_ticks(uint32_t timeout_ms)
{
  /* Ceiling conversion so watchdog deadlines never expire earlier than
   * requested (Astra m-03). */

  uint64_t ticks = ((uint64_t)timeout_ms * (uint64_t)MCXW72_WDOG_CLK_HZ + 999ull) / 1000ull;

  if (ticks < 2ull)
    {
      ticks = 2ull;
    }
  else if (ticks > 0xFFFFull)
    {
      ticks = 0xFFFFull;
    }

  return (uint16_t)ticks;
}

static uint32_t mcxw72_wdog_ticks_to_ms(uint16_t ticks)
{
  return (uint32_t)(((uint64_t)ticks * 1000ull) / MCXW72_WDOG_CLK_HZ);
}

static int mcxw72_wdog_start(FAR struct watchdog_lowerhalf_s *lower)
{
  FAR struct mcxw72_wdog_dev_s *priv = (FAR struct mcxw72_wdog_dev_s *)lower;
  uint32_t cs;
  int ret;

  mcxw72_wdog_ensure_32k_clk();

  /* CLK=1 (32.768 kHz), PRES=1 (/256 => 128 Hz), EN=1, UPDATE=1, CMD32EN=1 */

  cs = MCXW72_WDOG_CS_EN | MCXW72_WDOG_CS_PRES | MCXW72_WDOG_CS_CLK(1u) |
       MCXW72_WDOG_CS_UPDATE | MCXW72_WDOG_CS_CMD32EN;

  ret = mcxw72_wdog32_reconfig(priv->base, cs, priv->toval, 0u);
  if (ret == OK)
    {
      priv->started = true;
    }

  return ret;
}

static int mcxw72_wdog_stop(FAR struct watchdog_lowerhalf_s *lower)
{
  FAR struct mcxw72_wdog_dev_s *priv = (FAR struct mcxw72_wdog_dev_s *)lower;
  uint32_t cs;
  int ret;

  cs = MCXW72_WDOG_CS_PRES | MCXW72_WDOG_CS_CLK(1u) |
       MCXW72_WDOG_CS_UPDATE | MCXW72_WDOG_CS_CMD32EN;

  ret = mcxw72_wdog32_reconfig(priv->base, cs, 0xFFFFu, 0u);
  if (ret == OK)
    {
      priv->started = false;
    }

  return ret;
}

static int mcxw72_wdog_keepalive(FAR struct watchdog_lowerhalf_s *lower)
{
  FAR struct mcxw72_wdog_dev_s *priv = (FAR struct mcxw72_wdog_dev_s *)lower;

  if (priv->started)
    {
      mcxw72_wdog32_refresh(priv->base);
    }

  return OK;
}

static int mcxw72_wdog_getstatus(FAR struct watchdog_lowerhalf_s *lower,
                                 FAR struct watchdog_status_s *status)
{
  FAR struct mcxw72_wdog_dev_s *priv = (FAR struct mcxw72_wdog_dev_s *)lower;

  if (status == NULL)
    {
      return -EINVAL;
    }

  status->flags   = WDFLAGS_RESET | (priv->started ? WDFLAGS_ACTIVE : 0u);
  status->timeout = priv->timeout_ms;

  if (priv->started)
    {
      uint32_t cnt = getreg32(priv->base + MCXW72_WDOG_CNT_OFFSET) & 0xFFFFu;
      uint32_t rem = (cnt < (uint32_t)priv->toval)
                     ? ((uint32_t)priv->toval - cnt)
                     : 0u;
      status->timeleft = (uint32_t)(((uint64_t)rem * 1000ull) / MCXW72_WDOG_CLK_HZ);
    }
  else
    {
      status->timeleft = priv->timeout_ms;
    }

  return OK;
}

static int mcxw72_wdog_settimeout(FAR struct watchdog_lowerhalf_s *lower,
                                  uint32_t timeout)
{
  FAR struct mcxw72_wdog_dev_s *priv = (FAR struct mcxw72_wdog_dev_s *)lower;
  uint16_t toval;

  if (timeout < MCXW72_WDOG_MIN_MS || timeout > MCXW72_WDOG_MAX_MS)
    {
      return -EINVAL;
    }

  toval = mcxw72_wdog_ms_to_ticks(timeout);

  if (priv->started)
    {
      uint32_t cs = MCXW72_WDOG_CS_EN | MCXW72_WDOG_CS_PRES |
                    MCXW72_WDOG_CS_CLK(1u) | MCXW72_WDOG_CS_UPDATE |
                    MCXW72_WDOG_CS_CMD32EN;
      int ret = mcxw72_wdog32_reconfig(priv->base, cs, toval, 0u);
      if (ret < 0)
        {
          return ret;
        }
    }

  priv->toval      = toval;
  priv->timeout_ms = mcxw72_wdog_ticks_to_ms(toval);
  return OK;
}

int mcxw72_wdog_initialize(const char *devpath)
{
  int ret;

  if (devpath == NULL)
    {
      return -EINVAL;
    }

  g_wdog0_dev.started    = false;
  g_wdog0_dev.toval      = mcxw72_wdog_ms_to_ticks(MCXW72_WDOG_DEFAULT_MS);
  g_wdog0_dev.timeout_ms = mcxw72_wdog_ticks_to_ms(g_wdog0_dev.toval);

  /* Ensure WDOG0 stays stopped at registration and propagate failure (I-02) */

  ret = mcxw72_wdog_stop((FAR struct watchdog_lowerhalf_s *)&g_wdog0_dev);
  if (ret < 0)
    {
      return ret;
    }

  if (watchdog_register(devpath,
                        (FAR struct watchdog_lowerhalf_s *)&g_wdog0_dev) == NULL)
    {
      return -ENOMEM;
    }

  return OK;
}

#endif /* CONFIG_MCXW72_WDOG0 */
