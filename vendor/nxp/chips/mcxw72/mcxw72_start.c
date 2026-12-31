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
#define STCM_RAM_END   ((uintptr_t)CONFIG_RAM_START + (uintptr_t)CONFIG_RAM_SIZE)

const uintptr_t g_idle_topstack = IDLE_STACK_TOP;

void __start(void)
{
  const uint32_t *src;
  volatile uint32_t *dest;
  int clk_ret;

  /* Configure system clocks & disable watchdogs before RAM init */

  clk_ret = mcxw72_clock_init();

  /* 32-bit zero any pre-.data SRAM (e.g. .ram_vectors) for cold-POR ECC */

  for (dest = (volatile uint32_t *)(uintptr_t)CONFIG_RAM_START;
       dest < (volatile uint32_t *)_sdata; )
    {
      *dest++ = 0u;
    }

  /* Copy initialized .data from Flash to STCM using 32-bit ECC-safe stores */

  for (src = (const uint32_t *)_eronly, dest = (volatile uint32_t *)_sdata;
       dest < (volatile uint32_t *)_edata; )
    {
      *dest++ = *src++;
    }

  /* Clear .bss using 32-bit ECC-safe stores */

  for (dest = (volatile uint32_t *)_sbss; dest < (volatile uint32_t *)_ebss; )
    {
      *dest++ = 0u;
    }

  /* 32-bit zero the entire remaining STCM heap [IDLE_STACK_TOP, STCM_RAM_END)
   * so cold-POR ECC syndromes are valid before any task performs byte/halfword
   * writes (e.g. unoptimized -O0 stack locals or heap allocations).
   */

  for (dest = (volatile uint32_t *)IDLE_STACK_TOP;
       dest < (volatile uint32_t *)STCM_RAM_END; )
    {
      *dest++ = 0u;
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
