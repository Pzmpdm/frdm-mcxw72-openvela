/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_clock.c
 ****************************************************************************/

#include <nuttx/config.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "mcxw72_clock.h"

static int mcxw72_wdog_disable(uintptr_t base)
{
  uint32_t cs;
  uint32_t timeout;
  bool ulk_ok = false;
  bool rcs_ok = false;

  /* NXP WDOG32 disable sequence (matches MCXW727C SystemInit):
   * 1. Unlock via 32-bit or 16-bit CNT sequence per CMD32EN
   * 2. Wait for CS.ULK (bit 11) == 1
   * 3. Write TOVAL FIRST (writing CS commits and immediately relocks WDOG32!)
   * 4. Write CS with EN=0, UPDATE=1, CMD32EN=1
   * 5. Wait for CS.RCS (bit 10) == 1 and verify CS.EN == 0
   */

  if ((getreg32(base + MCXW72_WDOG_CS_OFFSET) & (1u << 13)) != 0u)
    {
      putreg32(MCXW72_WDOG_UNLOCK_KEY, base + MCXW72_WDOG_CNT_OFFSET);
    }
  else
    {
      putreg32(0xC520u, base + MCXW72_WDOG_CNT_OFFSET);
      putreg32(0xD928u, base + MCXW72_WDOG_CNT_OFFSET);
    }

  timeout = 500000u;
  while (timeout > 0u)
    {
      if ((getreg32(base + MCXW72_WDOG_CS_OFFSET) & (1u << 11)) != 0u)
        {
          ulk_ok = true;
          break;
        }
      timeout--;
    }

  if (!ulk_ok)
    {
      return -ETIMEDOUT;
    }

  putreg32(0xFFFFu, base + MCXW72_WDOG_TOVAL_OFFSET);

  cs  = getreg32(base + MCXW72_WDOG_CS_OFFSET);
  cs &= ~MCXW72_WDOG_CS_EN;
  cs |= MCXW72_WDOG_CS_UPDATE | (1u << 13); /* UPDATE | CMD32EN */
  putreg32(cs, base + MCXW72_WDOG_CS_OFFSET);

  timeout = 500000u;
  while (timeout > 0u)
    {
      if ((getreg32(base + MCXW72_WDOG_CS_OFFSET) & (1u << 10)) != 0u)
        {
          rcs_ok = true;
          break;
        }
      timeout--;
    }

  if (!rcs_ok)
    {
      return -ETIMEDOUT;
    }

  if ((getreg32(base + MCXW72_WDOG_CS_OFFSET) & MCXW72_WDOG_CS_EN) != 0u)
    {
      return -EIO;
    }

  return OK;
}

void mcxw72_mrcc_enable(uint32_t mrcc_offset)
{
  uintptr_t reg = MCXW72_MRCC0_BASE + mrcc_offset;
  uint32_t val = getreg32(reg);

  val &= ~MCXW72_MRCC_CC_MASK;
  val |= MCXW72_MRCC_CC_ENABLE | MCXW72_MRCC_RSTB;
  putreg32(val, reg);
}

void mcxw72_mrcc_config(uint32_t mrcc_offset, uint32_t src_mux,
                        uint32_t div_minus_1)
{
  uintptr_t reg = MCXW72_MRCC0_BASE + mrcc_offset;
  uint32_t val;

  /* Gate off clock while changing MUX and DIV */

  val = getreg32(reg);
  val &= ~(MCXW72_MRCC_CC_MASK | MCXW72_MRCC_MUX_MASK | MCXW72_MRCC_DIV_MASK);
  val |= ((src_mux & 0x7u) << MCXW72_MRCC_MUX_SHIFT) |
         ((div_minus_1 & 0xFu) << MCXW72_MRCC_DIV_SHIFT);
  putreg32(val, reg);

  /* Enable clock and release peripheral reset */

  val |= MCXW72_MRCC_CC_ENABLE | MCXW72_MRCC_RSTB;
  putreg32(val, reg);
}

void mcxw72_port_set_pcr(uint32_t port_base, uint32_t pin, uint32_t pcr_val)
{
  putreg32(pcr_val, MCXW72_PORT_PCR(port_base, pin));
}

int mcxw72_clock_init(void)
{
  uint32_t timeout;
  bool ready;
  int ret;

  /* Disable WDOG0 early (WDOG1 is clock-gated off at reset; touching it
   * without MRCC clock causes a precise BusFault on real MCXW727C silicon). */

  ret = mcxw72_wdog_disable(MCXW72_WDOG0_BASE);
  if (ret < 0)
    {
      return ret;
    }

  /* Configure FIRC for 96 MHz core clock and keep peripheral clock outputs
   * (FIRC_SCLK/FCLK/TCLK_PERIPH_EN = bits [10:8]) enabled for MRCC0. */

  if ((getreg32(MCXW72_SCG_FIRCCFG) & 0x7u) != MCXW72_SCG_FIRCCFG_96MHZ)
    {
      putreg32(MCXW72_SCG_FIRCCFG_96MHZ, MCXW72_SCG_FIRCCFG);
    }

  modifyreg32(MCXW72_SCG_FIRCCSR, 0u,
              MCXW72_SCG_FIRCCSR_EN | MCXW72_SCG_FIRCCSR_PERIPH_EN);

  timeout = 500000u;
  ready = false;
  while (timeout > 0u)
    {
      if ((getreg32(MCXW72_SCG_FIRCCSR) & MCXW72_SCG_FIRCCSR_VLD) != 0u)
        {
          ready = true;
          break;
        }
      timeout--;
    }

  if (!ready)
    {
      return -ETIMEDOUT;
    }

  /* Select FIRC as system clock (DIVCORE=0 -> /1 = 96MHz, DIVSLOW=3 -> /4 = 24MHz) */

  putreg32((MCXW72_SCG_SCS_FIRC << MCXW72_SCG_CSR_SCS_SHIFT) | 3u,
           MCXW72_SCG_RCCR);

  timeout = 500000u;
  ready = false;
  while (timeout > 0u)
    {
      if (((getreg32(MCXW72_SCG_CSR) & MCXW72_SCG_CSR_SCS_MASK) >>
           MCXW72_SCG_CSR_SCS_SHIFT) == MCXW72_SCG_SCS_FIRC)
        {
          ready = true;
          break;
        }
      timeout--;
    }

  if (!ready)
    {
      return -ETIMEDOUT;
    }

  return OK;
}

bool mcxw72_clock_is_ready(void)
{
  /* Derive readiness directly from SCG0 hardware registers so it remains
   * valid across pre-BSS early startup and runtime queries. */

  return ((getreg32(MCXW72_SCG_FIRCCSR) & MCXW72_SCG_FIRCCSR_VLD) != 0u) &&
         (((getreg32(MCXW72_SCG_CSR) & MCXW72_SCG_CSR_SCS_MASK) >>
           MCXW72_SCG_CSR_SCS_SHIFT) == MCXW72_SCG_SCS_FIRC);
}
