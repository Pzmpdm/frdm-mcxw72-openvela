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

static bool g_clock_ready = false;

static void mcxw72_wdog_disable(uintptr_t base)
{
  uint32_t cs;
  uint32_t timeout;

  /* NXP WDOG32 disable sequence (matches MCXW727C SystemInit):
   * 1. Unlock via 32-bit or 16-bit CNT sequence per CMD32EN
   * 2. Wait for CS.ULK (bit 11) == 1
   * 3. Write TOVAL FIRST (writing CS commits and immediately relocks WDOG32!)
   * 4. Write CS with EN=0, UPDATE=1, CMD32EN=1
   * 5. Wait for CS.RCS (bit 10) == 1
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
  while (((getreg32(base + MCXW72_WDOG_CS_OFFSET) & (1u << 11)) == 0u) &&
         timeout > 0u)
    {
      timeout--;
    }

  putreg32(0xFFFFu, base + MCXW72_WDOG_TOVAL_OFFSET);

  cs  = getreg32(base + MCXW72_WDOG_CS_OFFSET);
  cs &= ~MCXW72_WDOG_CS_EN;
  cs |= MCXW72_WDOG_CS_UPDATE | (1u << 13); /* UPDATE | CMD32EN */
  putreg32(cs, base + MCXW72_WDOG_CS_OFFSET);

  timeout = 500000u;
  while (((getreg32(base + MCXW72_WDOG_CS_OFFSET) & (1u << 10)) == 0u) &&
         timeout > 0u)
    {
      timeout--;
    }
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

  g_clock_ready = false;

  /* Disable WDOG0 early (WDOG1 is clock-gated off at reset; touching it
   * without MRCC clock causes a precise BusFault on real MCXW727C silicon). */

  mcxw72_wdog_disable(MCXW72_WDOG0_BASE);

  /* Configure FIRC for 96 MHz core clock and keep peripheral clock outputs
   * (FIRC_SCLK/FCLK/TCLK_PERIPH_EN = bits [10:8]) enabled for MRCC0. */

  if ((getreg32(MCXW72_SCG_FIRCCFG) & 0x7u) != MCXW72_SCG_FIRCCFG_96MHZ)
    {
      putreg32(MCXW72_SCG_FIRCCFG_96MHZ, MCXW72_SCG_FIRCCFG);
    }

  modifyreg32(MCXW72_SCG_FIRCCSR, 0u,
              MCXW72_SCG_FIRCCSR_EN | MCXW72_SCG_FIRCCSR_PERIPH_EN);

  timeout = 500000u;
  while ((getreg32(MCXW72_SCG_FIRCCSR) & MCXW72_SCG_FIRCCSR_VLD) == 0u)
    {
      if (--timeout == 0u)
        {
          return -ETIMEDOUT;
        }
    }

  /* Select FIRC as system clock (DIVCORE=0 -> /1 = 96MHz, DIVSLOW=3 -> /4 = 24MHz) */

  putreg32((MCXW72_SCG_SCS_FIRC << MCXW72_SCG_CSR_SCS_SHIFT) | 3u,
           MCXW72_SCG_RCCR);

  timeout = 500000u;
  while (((getreg32(MCXW72_SCG_CSR) & MCXW72_SCG_CSR_SCS_MASK) >>
          MCXW72_SCG_CSR_SCS_SHIFT) != MCXW72_SCG_SCS_FIRC)
    {
      if (--timeout == 0u)
        {
          return -ETIMEDOUT;
        }
    }

  g_clock_ready = true;
  return OK;
}

bool mcxw72_clock_is_ready(void)
{
  return g_clock_ready;
}
