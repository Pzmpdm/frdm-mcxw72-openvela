/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_start.c
 ****************************************************************************/

#include <nuttx/config.h>
#include <stdint.h>

#include <nuttx/arch.h>
#include <nuttx/board.h>
#include <nuttx/init.h>
#include <arch/board/board.h>

#include "arm_internal.h"
#include "nvic.h"
#include "mcxw72_clock.h"

#define IDLE_STACK_TOP ((uintptr_t)_ebss + CONFIG_IDLETHREAD_STACKSIZE)

const uintptr_t g_idle_topstack = IDLE_STACK_TOP;

void __start(void)
{
  const uint32_t *src;
  uint32_t *dest;
  int clk_ret;

  /* Configure system clocks & disable watchdogs before RAM init */

  clk_ret = mcxw72_clock_init();

  /* Clear .bss */

  for (dest = (uint32_t *)_sbss; dest < (uint32_t *)_ebss; )
    {
      *dest++ = 0u;
    }

  /* Copy initialized .data from Flash to STCM */

  for (src = (const uint32_t *)_eronly, dest = (uint32_t *)_sdata;
       dest < (uint32_t *)_edata; )
    {
      *dest++ = *src++;
    }

  /* Halt with panic LED if SCG0 clock bringup timed out */

  if (clk_ret < 0)
    {
#ifdef CONFIG_ARCH_LEDS
      board_autoled_on(LED_PANIC);
#endif
      for (; ; )
        {
          __asm__ volatile("wfi");
        }
    }

#ifdef CONFIG_ARCH_FPU
  /* Enable Cortex-M33 FPU (CP10/CP11) */

  arm_fpuconfig();
#endif

  /* Early console UART initialization so up_putc / syslog work immediately */

  mcxw72_lowsetup();

#ifdef CONFIG_ARM_MPU_EARLY_RESET
  mpu_reset();
#endif

  /* Enter NuttX/openvela kernel */

  nx_start();

  for (; ; )
    {
    }
}
