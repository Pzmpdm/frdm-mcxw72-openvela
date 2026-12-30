/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_tpm.c
 *
 * NXP MCXW727C TPM0 3-channel multichannel PWM lower-half driver (/dev/pwm0)
 *
 * Hardware mapping on FRDM-MCXW72 (SCH-91744 Rev D / MCXW727CMFTA):
 *   TPM0 Base : 0x4003_1000, MRCC_TPM0 offset 0x0C4
 *   Clock     : FIRC (96 MHz) / 6 = 16 MHz functional clock
 *   Channel 1 : TPM0_CH0 -> PTA21 (ALT5) -> D13 Red   (active-low)
 *   Channel 2 : TPM0_CH1 -> PTA20 (ALT5) -> D13 Blue  (active-low)
 *   Channel 3 : TPM0_CH2 -> PTA19 (ALT5) -> D13 Green (active-low)
 *
 * Ownership & safety invariants:
 *   - While /dev/pwm0 is open, TPM0 holds exclusive ownership of D13
 *     (PTA19/20/21). mcxw72_userleds.c queries mcxw72_tpm0_owns_d13() and
 *     skips D13 writes while keeping D14 User Blue (PTC1) independent.
 *   - Invalid frequency, channel, polarity, duplicate channel, or duty
 *     requests are rejected atomically with -EINVAL before touching hardware.
 *   - Stop and shutdown always disable the TPM counter and return PTA19/20/21
 *     to GPIO output HIGH (deterministic active-low D13 OFF).
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <nuttx/irq.h>
#include <nuttx/timers/pwm.h>

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "hardware/mcxw72_tpm.h"
#include "mcxw72_clock.h"
#include "mcxw72_gpio.h"
#include "mcxw72_tpm.h"

#ifdef CONFIG_MCXW72_TPM0_PWM

#ifndef CONFIG_PWM_MULTICHAN
#  error "CONFIG_MCXW72_TPM0_PWM requires CONFIG_PWM_MULTICHAN=y"
#endif

#if CONFIG_PWM_NCHANNELS < 3
#  error "CONFIG_MCXW72_TPM0_PWM requires CONFIG_PWM_NCHANNELS >= 3"
#endif

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define MCXW72_TPM0_MRCC_DIV_MINUS1  5u         /* 96 MHz / 6 = 16 MHz */
#define MCXW72_TPM0_CLK_HZ           16000000u  /* Functional clock */
#define MCXW72_TPM0_MAX_FREQ_HZ      1000000u   /* >= 16 ticks/period */
#define MCXW72_TPM0_MIN_FREQ_HZ      1u
#define MCXW72_TPM0_NCHANNELS        3u
#define MCXW72_TPM0_SYNC_TIMEOUT     100000u

/* FRDM-MCXW72 D13 RGB pins: CH0=PTA21(R), CH1=PTA20(B), CH2=PTA19(G) */

static const uint32_t g_tpm0_pins[MCXW72_TPM0_NCHANNELS] =
{
  21u, /* CH0 -> D13 Red   */
  20u, /* CH1 -> D13 Blue  */
  19u  /* CH2 -> D13 Green */
};

/****************************************************************************
 * Private Types
 ****************************************************************************/

struct mcxw72_tpm_dev_s
{
  const struct pwm_ops_s *ops;
  uintptr_t               base;
  uint32_t                mrcc_off;
  uint32_t                clk_hz;
  bool                    running;
  uint32_t                cur_ps;
  uint32_t                cur_mod;
  uint32_t                cur_cnsc[MCXW72_TPM0_NCHANNELS];
};

/****************************************************************************
 * Private Function Prototypes
 ****************************************************************************/

static int mcxw72_tpm_setup(FAR struct pwm_lowerhalf_s *dev);
static int mcxw72_tpm_shutdown(FAR struct pwm_lowerhalf_s *dev);
static int mcxw72_tpm_start(FAR struct pwm_lowerhalf_s *dev,
                            FAR const struct pwm_info_s *info);
static int mcxw72_tpm_stop(FAR struct pwm_lowerhalf_s *dev);
static int mcxw72_tpm_ioctl(FAR struct pwm_lowerhalf_s *dev,
                            int cmd, unsigned long arg);

/****************************************************************************
 * Private Data
 ****************************************************************************/

static const struct pwm_ops_s g_tpm_ops =
{
  .setup    = mcxw72_tpm_setup,
  .shutdown = mcxw72_tpm_shutdown,
  .start    = mcxw72_tpm_start,
  .stop     = mcxw72_tpm_stop,
  .ioctl    = mcxw72_tpm_ioctl,
};

static struct mcxw72_tpm_dev_s g_tpm0_dev =
{
  .ops      = &g_tpm_ops,
  .base     = MCXW72_TPM0_BASE,
  .mrcc_off = MCXW72_MRCC_TPM0_OFF,
  .clk_hz   = MCXW72_TPM0_CLK_HZ,
  .running  = false,
  .cur_ps   = 0u,
  .cur_mod  = 0u,
};

static volatile bool g_tpm0_owns_d13 = false;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static void mcxw72_tpm_d13_pins_off(void)
{
  uint32_t i;

  /* Drive PTA19/20/21 as GPIO outputs HIGH (active-low D13 OFF) */

  for (i = 0u; i < MCXW72_TPM0_NCHANNELS; i++)
    {
      mcxw72_gpio_config_output(MCXW72_PORTA, g_tpm0_pins[i], true);
    }
}

static void mcxw72_tpm_d13_pins_pwm(void)
{
  uint32_t i;

  /* Mux PTA19/20/21 to ALT5 (TPM0_CH2/CH1/CH0) with high drive strength */

  mcxw72_mrcc_enable(MCXW72_MRCC_PORTA_OFF);
  for (i = 0u; i < MCXW72_TPM0_NCHANNELS; i++)
    {
      mcxw72_port_set_pcr(MCXW72_PORTA_BASE, g_tpm0_pins[i],
                          MCXW72_PORT_PCR_MUX(5u) | MCXW72_PORT_PCR_DSE);
    }
}

static void mcxw72_tpm_halt_counter(uintptr_t base)
{
  uint32_t timeout = MCXW72_TPM0_SYNC_TIMEOUT;

  /* Set CMOD=0, PS=0 and W1C-clear TOF */

  putreg32(MCXW72_TPM_SC_TOF, base + MCXW72_TPM_SC_OFF);
  while (timeout > 0u)
    {
      if ((getreg32(base + MCXW72_TPM_SC_OFF) & MCXW72_TPM_SC_CMOD_MASK) == 0u)
        {
          break;
        }
      timeout--;
    }

  putreg32(0u, base + MCXW72_TPM_CNT_OFF);
}

static int mcxw72_tpm_compute_timing(uint32_t clk_hz, uint32_t freq_hz,
                                     uint32_t *out_ps, uint32_t *out_period)
{
  uint32_t ps;

  if (freq_hz < MCXW72_TPM0_MIN_FREQ_HZ || freq_hz > MCXW72_TPM0_MAX_FREQ_HZ)
    {
      return -EINVAL;
    }

  for (ps = 0u; ps <= 7u; ps++)
    {
      uint32_t tclk = clk_hz >> ps;
      uint32_t period = (tclk + (freq_hz / 2u)) / freq_hz;

      if (period < 2u)
        {
          return -EINVAL;
        }

      /* Prefer <= 65536 ticks when possible; PS=7 falls back to 32-bit MOD */

      if (period <= 65536u || ps == 7u)
        {
          *out_ps     = ps;
          *out_period = period;
          return OK;
        }
    }

  return -EINVAL;
}

static uint32_t mcxw72_tpm_duty_to_cnv(uint32_t period, ub16_t duty)
{
  if (duty == 0u)
    {
      return 0u;
    }

  /* NuttX ub16_t maximum is 0xFFFF (65535/65536); also accept b16ONE 0x10000.
   * Setting CnV == period (MOD + 1) guarantees glitch-free 100% ON. */

  if (duty >= 0xFFFFu)
    {
      return period;
    }

  return (uint32_t)((((uint64_t)period * (uint64_t)duty) + 0x8000ull) >> 16);
}

/****************************************************************************
 * Lower-Half Operations
 ****************************************************************************/

static int mcxw72_tpm_setup(FAR struct pwm_lowerhalf_s *dev)
{
  FAR struct mcxw72_tpm_dev_s *priv = (FAR struct mcxw72_tpm_dev_s *)dev;
  irqstate_t flags;
  uint32_t i;

  /* Claim exclusive ownership of D13 RGB pins and drive pins deterministically
   * OFF atomically under IRQ lock so a concurrent /dev/userleds writer cannot
   * interleave between ownership check and GPIO write (M-01). */

  flags = up_irq_save();
  g_tpm0_owns_d13 = true;
  mcxw72_tpm_d13_pins_off();
  up_irq_restore(flags);

  /* Configure MRCC_TPM0: FIRC (96 MHz) / 6 = 16 MHz, release reset */

  mcxw72_mrcc_config(priv->mrcc_off, MCXW72_MRCC_SRC_FRO192M,
                     MCXW72_TPM0_MRCC_DIV_MINUS1);

  /* Software-reset TPM0 registers to a clean baseline */

  putreg32(MCXW72_TPM_GLOBAL_RST, priv->base + MCXW72_TPM_GLOBAL_OFF);
  putreg32(0u, priv->base + MCXW72_TPM_GLOBAL_OFF);

  mcxw72_tpm_halt_counter(priv->base);
  putreg32(0u, priv->base + MCXW72_TPM_POL_OFF);
  putreg32(0u, priv->base + MCXW72_TPM_MOD_OFF);

  for (i = 0u; i < MCXW72_TPM0_NCHANNELS; i++)
    {
      putreg32(0u, priv->base + MCXW72_TPM_CnSC_OFF(i));
      putreg32(0u, priv->base + MCXW72_TPM_CnV_OFF(i));
      priv->cur_cnsc[i] = 0u;
    }

  priv->running = false;
  priv->cur_ps  = 0u;
  priv->cur_mod = 0u;
  return OK;
}

static int mcxw72_tpm_stop(FAR struct pwm_lowerhalf_s *dev)
{
  FAR struct mcxw72_tpm_dev_s *priv = (FAR struct mcxw72_tpm_dev_s *)dev;
  uint32_t i;

  /* Switch pins to GPIO HIGH (deterministic D13 OFF) before halting TPM */

  mcxw72_tpm_d13_pins_off();

  mcxw72_tpm_halt_counter(priv->base);
  for (i = 0u; i < MCXW72_TPM0_NCHANNELS; i++)
    {
      putreg32(0u, priv->base + MCXW72_TPM_CnSC_OFF(i));
      putreg32(0u, priv->base + MCXW72_TPM_CnV_OFF(i));
      priv->cur_cnsc[i] = 0u;
    }

  priv->running = false;
  return OK;
}

static int mcxw72_tpm_shutdown(FAR struct pwm_lowerhalf_s *dev)
{
  irqstate_t flags;

  (void)mcxw72_tpm_stop(dev);

  /* Release D13 ownership atomically after leaving PTA19/20/21 HIGH (OFF) */

  flags = up_irq_save();
  mcxw72_tpm_d13_pins_off();
  g_tpm0_owns_d13 = false;
  up_irq_restore(flags);

  return OK;
}

static int mcxw72_tpm_start(FAR struct pwm_lowerhalf_s *dev,
                            FAR const struct pwm_info_s *info)
{
  FAR struct mcxw72_tpm_dev_s *priv = (FAR struct mcxw72_tpm_dev_s *)dev;
  uint32_t ps = 0u;
  uint32_t period = 0u;
  uint32_t mod;
  uint32_t cnsc[MCXW72_TPM0_NCHANNELS];
  uint32_t cnv[MCXW72_TPM0_NCHANNELS];
  uint32_t seen_mask = 0u;
  bool same_mode;
  uint32_t i;
  int ret;

  if (info == NULL)
    {
      return -EINVAL;
    }

  /* 1. Validate frequency and compute prescaler + period atomically */

  ret = mcxw72_tpm_compute_timing(priv->clk_hz, (uint32_t)info->frequency,
                                  &ps, &period);
  if (ret < 0)
    {
      return ret;
    }

  mod = period - 1u;

  /* Default all 3 hardware channels to low-true EPWM 0% (D13 active-low OFF) */

  for (i = 0u; i < MCXW72_TPM0_NCHANNELS; i++)
    {
      cnsc[i] = MCXW72_TPM_EPWM_LOWTRUE;
      cnv[i]  = 0u;
    }

  /* 2. Validate every requested channel entry before touching hardware */

  for (i = 0u; i < CONFIG_PWM_NCHANNELS; i++)
    {
      int8_t ch = info->channels[i].channel;
      uint32_t hw_ch;
      uint8_t cpol;
      ub16_t duty;

      if (ch == -1)
        {
          break;
        }

      if (ch == 0)
        {
          continue;
        }

      if (ch < 1 || ch > (int8_t)MCXW72_TPM0_NCHANNELS)
        {
          return -EINVAL;
        }

      hw_ch = (uint32_t)(ch - 1);
      if ((seen_mask & (1u << hw_ch)) != 0u)
        {
          /* Reject duplicate channel entries */

          return -EINVAL;
        }

      duty = info->channels[i].duty;
      if (duty > 0x10000u)
        {
          return -EINVAL;
        }

      cpol = info->channels[i].cpol;
      if (cpol == PWM_CPOL_NDEF || cpol == PWM_CPOL_LOW)
        {
          cnsc[hw_ch] = MCXW72_TPM_EPWM_LOWTRUE;
        }
      else if (cpol == PWM_CPOL_HIGH)
        {
          cnsc[hw_ch] = MCXW72_TPM_EPWM_HIGHTRUE;
        }
      else
        {
          return -EINVAL;
        }

      cnv[hw_ch] = mcxw72_tpm_duty_to_cnv(period, duty);
      seen_mask |= (1u << hw_ch);
    }

  if (seen_mask == 0u)
    {
      return -EINVAL;
    }

  /* 3. Program hardware: glitch-free live CnV update if timing/mode unchanged */

  same_mode = priv->running &&
              (priv->cur_ps == ps) &&
              (priv->cur_mod == mod);
  for (i = 0u; same_mode && i < MCXW72_TPM0_NCHANNELS; i++)
    {
      if (priv->cur_cnsc[i] != cnsc[i])
        {
          same_mode = false;
        }
    }

  if (same_mode)
    {
      for (i = 0u; i < MCXW72_TPM0_NCHANNELS; i++)
        {
          putreg32(cnv[i], priv->base + MCXW72_TPM_CnV_OFF(i));
        }

      return OK;
    }

  /* Full (re-)configuration: halt counter, program MOD/CnSC/CnV, mux ALT5, start */

  mcxw72_tpm_halt_counter(priv->base);
  putreg32(0u, priv->base + MCXW72_TPM_POL_OFF);
  putreg32(mod, priv->base + MCXW72_TPM_MOD_OFF);

  for (i = 0u; i < MCXW72_TPM0_NCHANNELS; i++)
    {
      putreg32(cnsc[i], priv->base + MCXW72_TPM_CnSC_OFF(i));
      putreg32(cnv[i], priv->base + MCXW72_TPM_CnV_OFF(i));
      priv->cur_cnsc[i] = cnsc[i];
    }

  mcxw72_tpm_d13_pins_pwm();

  putreg32(MCXW72_TPM_SC_CMOD_LPTPM | MCXW72_TPM_SC_PS(ps),
           priv->base + MCXW72_TPM_SC_OFF);

  priv->cur_ps  = ps;
  priv->cur_mod = mod;
  priv->running = true;
  return OK;
}

static int mcxw72_tpm_ioctl(FAR struct pwm_lowerhalf_s *dev,
                            int cmd, unsigned long arg)
{
  UNUSED(dev);
  UNUSED(cmd);
  UNUSED(arg);
  return -ENOTTY;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

bool mcxw72_tpm0_owns_d13(void)
{
  return g_tpm0_owns_d13;
}

int mcxw72_tpm_pwm_initialize(const char *devpath, int timer)
{
  if (timer != 0 || devpath == NULL)
    {
      return -EINVAL;
    }

  /* Keep D13 untouched at registration (owned by /dev/userleds until open) */

  g_tpm0_owns_d13 = false;
  return pwm_register(devpath, (FAR struct pwm_lowerhalf_s *)&g_tpm0_dev);
}

#endif /* CONFIG_MCXW72_TPM0_PWM */
