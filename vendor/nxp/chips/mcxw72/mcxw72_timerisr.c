/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_timerisr.c
 ****************************************************************************/

#include <nuttx/config.h>
#include <stdint.h>
#include <time.h>

#include <nuttx/arch.h>
#include <nuttx/irq.h>
#include <arch/irq.h>
#include <arch/board/board.h>

#include "nvic.h"
#include "clock/clock.h"
#include "arm_internal.h"
#include "mcxw72_clock.h"

#define SYSTICK_RELOAD ((MCXW72_CORE_CLK_HZ / CLK_TCK) - 1u)

#if SYSTICK_RELOAD > 0x00ffffffu
#  error "SYSTICK_RELOAD exceeds 24-bit SysTick counter"
#endif

static int mcxw72_timerisr(int irq, void *context, void *arg)
{
  nxsched_process_timer();
  return 0;
}

void up_timer_initialize(void)
{
  uint32_t regval;

  regval  = getreg32(NVIC_SYSH12_15_PRIORITY);
  regval &= ~NVIC_SYSH_PRIORITY_PR15_MASK;
  regval |= ((uint32_t)NVIC_SYSH_PRIORITY_DEFAULT <<
             NVIC_SYSH_PRIORITY_PR15_SHIFT);
  putreg32(regval, NVIC_SYSH12_15_PRIORITY);

  putreg32(SYSTICK_RELOAD, NVIC_SYSTICK_RELOAD);
  putreg32(0u, NVIC_SYSTICK_CURRENT);

  irq_attach(MCXW72_IRQ_SYSTICK, mcxw72_timerisr, NULL);

  putreg32(NVIC_SYSTICK_CTRL_CLKSOURCE |
           NVIC_SYSTICK_CTRL_TICKINT |
           NVIC_SYSTICK_CTRL_ENABLE,
           NVIC_SYSTICK_CTRL);

  up_enable_irq(MCXW72_IRQ_SYSTICK);
}
