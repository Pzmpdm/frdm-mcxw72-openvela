/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_vectors.c
 *
 * ARMv8-M vector table for NXP MCXW727C with NXP ROM bootloader header
 * slots [8..10] (0x20..0x28: imageLength, imageType, authBlockOffset) and
 * [13] (0x34: imageLoadAddress) kept zeroed for plain unsigned Flash boot.
 ****************************************************************************/

#include <nuttx/config.h>

#include "chip.h"
#include "arm_internal.h"
#include "ram_vectors.h"
#include "nvic.h"

#define IDLE_STACK (_ebss + CONFIG_IDLETHREAD_STACKSIZE)

extern void __start(void);
extern void exception_common(void);
extern void exception_direct(void);

static void start(void)
{
  /* Set MSP & PSP to the value at reset */

  arm_initialize_stack();

  /* Zero lr to mark the end of backtrace */

  __asm__ volatile ("mov lr, %0\n\t"
                    "bx      %1\n\t"
                    :
                    : "r"(0), "r"(__start));
}

const void * const _vectors[] locate_data(".vectors")
                              aligned_data(VECTAB_ALIGN) =
{
  /* 0: Initial stack pointer */

  IDLE_STACK,

  /* 1: Reset handler */

  start,

  /* 2..7: NMI, HardFault, MemManage, BusFault, UsageFault, SecureFault */

  [2 ... 7] = &exception_common,

  /* 8..10 (0x20..0x28): NXP MCX ROM bootloader image header fields
   *   [8]  imageLength     = 0 (plain image)
   *   [9]  imageType       = 0 (plain unsigned bootable image)
   *   [10] authBlockOffset = 0 (no authentication block)
   */

  [8]  = (const void *)0,
  [9]  = (const void *)0,
  [10] = (const void *)0,

  /* 11..12: SVCall, DebugMonitor */

  [11] = &exception_common,
  [12] = &exception_common,

  /* 13 (0x34): Reserved / NXP ROM imageLoadAddress = 0 */

  [13] = (const void *)0,

  /* 14: PendSV */

  [14] = &exception_common,

  /* 15..(15 + ARMV8M_PERIPHERAL_INTERRUPTS): SysTick + 78 external IRQs */

  [(NVIC_IRQ_PENDSV + 1) ... (15 + ARMV8M_PERIPHERAL_INTERRUPTS)]
       = &exception_direct,
};
