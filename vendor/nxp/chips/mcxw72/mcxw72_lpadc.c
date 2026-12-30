/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_lpadc.c
 *
 * LPADC0 + VREF0 driver for NXP FRDM-MCXW72 ALS-PT19 ambient light sensor
 * (PTD3 / ADC0_B6 -> Channel 2 Side B, 16-bit single-ended, 128x average).
 ****************************************************************************/

#include <nuttx/config.h>

#include <stdint.h>
#include <stdbool.h>
#include <errno.h>

#include <nuttx/mutex.h>

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "mcxw72_clock.h"
#include "mcxw72_lpadc.h"

#ifdef CONFIG_MCXW72_LPADC0

/* VREF0 register offsets & bits */

#define VREF_CSR_OFF        0x08u
#define VREF_CSR_HCBGEN     (1u << 0)
#define VREF_CSR_LPBGEN     (1u << 1)
#define VREF_CSR_CHOPEN     (1u << 3)
#define VREF_CSR_ICOMPEN    (1u << 4)
#define VREF_CSR_REGEN      (1u << 5)

/* LPADC0 register offsets & bits */

#define ADC_CTRL_OFF        0x10u
#define ADC_STAT_OFF        0x14u
#define ADC_CFG_OFF         0x20u
#define ADC_SWTRIG_OFF      0x34u
#define ADC_TCTRL0_OFF      0xA0u
#define ADC_GCC0_OFF        0xF0u
#define ADC_GCC1_OFF        0xF4u
#define ADC_GCR0_OFF        0xF8u
#define ADC_GCR1_OFF        0xFCu
#define ADC_CMDL0_OFF       0x100u /* CMD1 slot */
#define ADC_CMDH0_OFF       0x104u /* CMD1 slot */
#define ADC_RESFIFO0_OFF    0x300u

#define ADC_CTRL_ADCEN      (1u << 0)
#define ADC_CTRL_RST        (1u << 1)
#define ADC_CTRL_CAL_REQ    (1u << 3)
#define ADC_CTRL_CALOFS     (1u << 4)
#define ADC_CTRL_RSTFIFO0   (1u << 8)
#define ADC_CTRL_CAL_AVGS(x) (((uint32_t)(x) & 0xFu) << 16)

#define ADC_STAT_CAL_RDY    (1u << 10)
#define ADC_GCC_RDY         (1u << 24)
#define ADC_GCR_RDY         (1u << 24)

#define ADC_CFG_PWRSEL(x)   (((uint32_t)(x) & 0x3u) << 4)
#define ADC_CFG_REFSEL(x)   (((uint32_t)(x) & 0x3u) << 6)
#define ADC_CFG_PUDLY(x)    (((uint32_t)(x) & 0xFFu) << 16)
#define ADC_CFG_PWREN       (1u << 28)

/* CMDL: ADCH=2, CTYPE=1 (Single-Ended Side B), MODE=1 (16-bit high res) */

#define ADC_CMDL_ADCH(x)    ((uint32_t)(x) & 0x1Fu)
#define ADC_CMDL_CTYPE_B    (1u << 5)
#define ADC_CMDL_MODE_16BIT (1u << 7)

/* CMDH: AVGS=7 (128 conversions averaged), STS=3 */

#define ADC_CMDH_STS(x)     (((uint32_t)(x) & 0x7u) << 8)
#define ADC_CMDH_AVGS(x)    (((uint32_t)(x) & 0x7u) << 12)

#define ADC_TCTRL_TCMD(x)   (((uint32_t)(x) & 0xFu) << 24)
#define ADC_RESFIFO_VALID   (1u << 31)
#define ADC_RESFIFO_D_MASK  0xFFFFu

static mutex_t g_lpadc_lock = NXMUTEX_INITIALIZER;
static bool    g_lpadc_inited = false;

static int mcxw72_lpadc_finish_gain_cal(uintptr_t gcc_off, uintptr_t gcr_off)
{
  uint32_t gcc = getreg32(MCXW72_ADC0_BASE + gcc_off);
  if ((gcc & ADC_GCC_RDY) == 0u)
    {
      return -ETIMEDOUT;
    }

  /* Per NXP LPADC RM: compute gain adjustment from 16-bit signed GCC[15:0] */

  int32_t a = (int32_t)(int16_t)(gcc & 0xFFFFu);
  int32_t denom = 0x20000 - a;
  if (denom <= 0)
    {
      return -EIO;
    }

  uint32_t gcr_val = (uint32_t)(((int64_t)0x20000 * 0x10000) / denom) & 0xFFFFu;
  putreg32(gcr_val | ADC_GCR_RDY, MCXW72_ADC0_BASE + gcr_off);
  return OK;
}

int mcxw72_lpadc0_init(void)
{
  uint32_t timeout;
  int ret;

  nxmutex_lock(&g_lpadc_lock);
  if (g_lpadc_inited)
    {
      nxmutex_unlock(&g_lpadc_lock);
      return OK;
    }

  /* PTD3 analog input (MUX=0, pull disabled; PORTD always clocked) */

  mcxw72_port_set_pcr(MCXW72_PORTD_BASE, 3u, 0u);

  /* Enable VREF0 bandgap & LPADC0 clock (FRO192M / 4 = 48 MHz) */

  mcxw72_mrcc_enable(MCXW72_MRCC_VREF0_OFF);
  putreg32(VREF_CSR_HCBGEN | VREF_CSR_LPBGEN | VREF_CSR_CHOPEN |
           VREF_CSR_ICOMPEN | VREF_CSR_REGEN,
           MCXW72_VREF0_BASE + VREF_CSR_OFF);

  mcxw72_mrcc_config(MCXW72_MRCC_LPADC0_OFF, MCXW72_MRCC_SRC_FRO192M, 3u);

  /* Software reset ADC0 & FIFOs */

  putreg32(ADC_CTRL_RST | ADC_CTRL_RSTFIFO0, MCXW72_ADC0_BASE + ADC_CTRL_OFF);
  putreg32(0u, MCXW72_ADC0_BASE + ADC_CTRL_OFF);

  /* Configure PWRSEL=3 (Alt4), REFSEL=1 (Alt2 = VDDA/VREFH), PWREN=1 */

  putreg32(ADC_CFG_PWREN | ADC_CFG_PUDLY(0x80u) |
           ADC_CFG_REFSEL(1u) | ADC_CFG_PWRSEL(3u),
           MCXW72_ADC0_BASE + ADC_CFG_OFF);

  /* Step 1: Offset calibration (CALOFS) */

  putreg32(ADC_CTRL_ADCEN | ADC_CTRL_CAL_AVGS(5u) | ADC_CTRL_CALOFS,
           MCXW72_ADC0_BASE + ADC_CTRL_OFF);

  timeout = 200000u;
  while ((getreg32(MCXW72_ADC0_BASE + ADC_CTRL_OFF) & ADC_CTRL_CALOFS) != 0u)
    {
      if (--timeout == 0u)
        {
          nxmutex_unlock(&g_lpadc_lock);
          return -ETIMEDOUT;
        }
    }

  /* Step 2: Gain / auto-calibration (CAL_REQ) & wait for GCC0/GCC1 RDY.
   * On real MCXW727C silicon STAT.CAL_RDY is bit 11 (0x800), and waiting on
   * both GCC0.RDY and GCC1.RDY guarantees both calibration words are valid. */

  modifyreg32(MCXW72_ADC0_BASE + ADC_CTRL_OFF, 0u, ADC_CTRL_CAL_REQ);

  timeout = 500000u;
  bool cal_ok = false;
  while (timeout > 0u)
    {
      if (((getreg32(MCXW72_ADC0_BASE + ADC_GCC0_OFF) & ADC_GCC_RDY) != 0u) &&
          ((getreg32(MCXW72_ADC0_BASE + ADC_GCC1_OFF) & ADC_GCC_RDY) != 0u))
        {
          cal_ok = true;
          break;
        }
      timeout--;
    }

  if (!cal_ok)
    {
      nxmutex_unlock(&g_lpadc_lock);
      return -ETIMEDOUT;
    }

  /* Commit gain calibration results to GCR0 / GCR1 (Side A & Side B) */

  ret = mcxw72_lpadc_finish_gain_cal(ADC_GCC0_OFF, ADC_GCR0_OFF);
  if (ret == OK)
    {
      ret = mcxw72_lpadc_finish_gain_cal(ADC_GCC1_OFF, ADC_GCR1_OFF);
    }

  if (ret < 0)
    {
      nxmutex_unlock(&g_lpadc_lock);
      return ret;
    }

  /* Configure CMD1 (index 0): Channel 2 Side B, 16-bit, 128x hardware average */

  putreg32(ADC_CMDL_ADCH(2u) | ADC_CMDL_CTYPE_B | ADC_CMDL_MODE_16BIT,
           MCXW72_ADC0_BASE + ADC_CMDL0_OFF);
  putreg32(ADC_CMDH_AVGS(7u) | ADC_CMDH_STS(3u),
           MCXW72_ADC0_BASE + ADC_CMDH0_OFF);

  /* Trigger 0 -> CMD1, software triggered (HTEN=0), FIFO0 */

  putreg32(ADC_TCTRL_TCMD(1u), MCXW72_ADC0_BASE + ADC_TCTRL0_OFF);

  g_lpadc_inited = true;
  nxmutex_unlock(&g_lpadc_lock);
  return OK;
}

int mcxw72_lpadc0_read_ch2b(uint16_t *out_raw)
{
  uint32_t timeout = 200000u;
  uint32_t res;
  int ret;

  if (out_raw == NULL)
    {
      return -EINVAL;
    }

  if (!g_lpadc_inited)
    {
      ret = mcxw72_lpadc0_init();
      if (ret < 0)
        {
          return ret;
        }
    }

  nxmutex_lock(&g_lpadc_lock);

  /* Software trigger 0 */

  putreg32(1u << 0, MCXW72_ADC0_BASE + ADC_SWTRIG_OFF);

  while (timeout--)
    {
      res = getreg32(MCXW72_ADC0_BASE + ADC_RESFIFO0_OFF);
      if ((res & ADC_RESFIFO_VALID) != 0u)
        {
          *out_raw = (uint16_t)(res & ADC_RESFIFO_D_MASK);
          nxmutex_unlock(&g_lpadc_lock);
          return OK;
        }
    }

  nxmutex_unlock(&g_lpadc_lock);
  return -ETIMEDOUT;
}

#endif /* CONFIG_MCXW72_LPADC0 */
