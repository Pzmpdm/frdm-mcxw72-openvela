/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_allocateheap.c
 ****************************************************************************/

#include <nuttx/config.h>
#include <stdint.h>

#include <nuttx/arch.h>
#include <arch/chip/chip.h>

#include "arm_internal.h"

#define MCXW72_RAM_END (MCXW72_STCM_BASE + MCXW72_STCM_MAIN_SZ)

void up_allocate_heap(void **heap_start, size_t *heap_size)
{
  uintptr_t start = g_idle_topstack;

  /* Keep 8-byte alignment */

  start = (start + 7u) & ~7u;

  *heap_start = (void *)start;
  *heap_size  = (size_t)(MCXW72_RAM_END - start);
}
