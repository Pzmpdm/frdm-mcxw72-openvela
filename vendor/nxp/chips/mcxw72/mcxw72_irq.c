/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_irq.c
 ****************************************************************************/

#include <nuttx/config.h>

#include <stdint.h>
#include <assert.h>
#include <debug.h>

#include <nuttx/irq.h>
#include <nuttx/arch.h>
#include <arch/irq.h>
#include <arch/arm_m/nvicpri.h>

#include "chip.h"
#include "nvic.h"
#include "ram_vectors.h"
#include "arm_internal.h"

#define DEFPRIORITY32 \
  (((uint32_t)NVIC_SYSH_PRIORITY_DEFAULT << 24) | \
   ((uint32_t)NVIC_SYSH_PRIORITY_DEFAULT << 16) | \
   ((uint32_t)NVIC_SYSH_PRIORITY_DEFAULT << 8)  | \
   ((uint32_t)NVIC_SYSH_PRIORITY_DEFAULT))

#define NVIC_ENA_OFFSET    (0)
#define NVIC_CLRENA_OFFSET (NVIC_IRQ0_31_CLEAR - NVIC_IRQ0_31_ENABLE)

static inline void mcxw72_prioritize_syscall(int priority)
{
  uint32_t regval;

  regval  = getreg32(NVIC_SYSH8_11_PRIORITY);
  regval &= ~NVIC_SYSH_PRIORITY_PR11_MASK;
  regval |= ((uint32_t)priority << NVIC_SYSH_PRIORITY_PR11_SHIFT);
  putreg32(regval, NVIC_SYSH8_11_PRIORITY);
}

static int mcxw72_irqinfo(int irq, uintptr_t *regaddr, uint32_t *bit,
                          uintptr_t offset)
{
  int n;

  DEBUGASSERT(irq >= MCXW72_IRQ_NMI && irq < NR_IRQS);

  if (irq >= MCXW72_IRQ_EXTINT)
    {
      n        = irq - MCXW72_IRQ_EXTINT;
      *regaddr = NVIC_IRQ_ENABLE(n) + offset;
      *bit     = (uint32_t)1u << (n & 0x1f);
    }
  else
    {
      *regaddr = NVIC_SYSHCON;
      if (irq == MCXW72_IRQ_MEMFAULT)
        {
          *bit = NVIC_SYSHCON_MEMFAULTENA;
        }
      else if (irq == MCXW72_IRQ_BUSFAULT)
        {
          *bit = NVIC_SYSHCON_BUSFAULTENA;
        }
      else if (irq == MCXW72_IRQ_USAGEFAULT)
        {
          *bit = NVIC_SYSHCON_USGFAULTENA;
        }
      else if (irq == MCXW72_IRQ_SYSTICK)
        {
          *regaddr = NVIC_SYSTICK_CTRL;
          *bit     = NVIC_SYSTICK_CTRL_ENABLE;
        }
      else
        {
          return ERROR;
        }
    }

  return OK;
}

void up_irqinitialize(void)
{
  uintptr_t regaddr;
  int num_priority_registers;
  int i;

  /* Disable all external interrupts */

  for (i = 0; i < MCXW72_IRQ_NEXTINT; i += 32)
    {
      putreg32(0xffffffffu, NVIC_IRQ_CLEAR(i));
    }

  /* Point VTOR to Flash vector table */

  putreg32((uint32_t)_vectors, NVIC_VECTAB);

#ifdef CONFIG_ARCH_RAMVECTORS
  arm_ramvec_initialize();
#endif

  /* Set default priority for system handlers & external IRQs */

  putreg32(DEFPRIORITY32, NVIC_SYSH4_7_PRIORITY);
  putreg32(DEFPRIORITY32, NVIC_SYSH8_11_PRIORITY);
  putreg32(DEFPRIORITY32, NVIC_SYSH12_15_PRIORITY);

  num_priority_registers = ((int)(getreg32(NVIC_ICTR) & 0x1fu) + 1) * 8;
  regaddr = NVIC_IRQ0_3_PRIORITY;
  while (num_priority_registers--)
    {
      putreg32(DEFPRIORITY32, regaddr);
      regaddr += 4;
    }

  /* Attach core Cortex-M33 exception handlers */

  irq_attach(MCXW72_IRQ_SVCALL, arm_svcall, NULL);
  irq_attach(MCXW72_IRQ_HARDFAULT, arm_hardfault, NULL);
  mcxw72_prioritize_syscall(NVIC_SYSH_SVCALL_PRIORITY);

#ifdef CONFIG_ARM_MPU
  irq_attach(MCXW72_IRQ_MEMFAULT, arm_memfault, NULL);
  up_enable_irq(MCXW72_IRQ_MEMFAULT);
#endif

#ifdef CONFIG_DEBUG_FEATURES
#ifndef CONFIG_ARM_MPU
  irq_attach(MCXW72_IRQ_MEMFAULT, arm_memfault, NULL);
#endif
  irq_attach(MCXW72_IRQ_BUSFAULT, arm_busfault, NULL);
  irq_attach(MCXW72_IRQ_USAGEFAULT, arm_usagefault, NULL);
  irq_attach(MCXW72_IRQ_DBGMONITOR, arm_dbgmonitor, NULL);
#endif

#ifndef CONFIG_SUPPRESS_INTERRUPTS
  arm_color_intstack();
  up_irq_enable();
#endif
}

void up_disable_irq(int irq)
{
  uintptr_t regaddr;
  uint32_t regval;
  uint32_t bit;

  if (mcxw72_irqinfo(irq, &regaddr, &bit, NVIC_CLRENA_OFFSET) == OK)
    {
      if (irq >= MCXW72_IRQ_EXTINT)
        {
          putreg32(bit, regaddr);
        }
      else
        {
          regval  = getreg32(regaddr);
          regval &= ~bit;
          putreg32(regval, regaddr);
        }
    }
}

void up_enable_irq(int irq)
{
  uintptr_t regaddr;
  uint32_t regval;
  uint32_t bit;

  if (mcxw72_irqinfo(irq, &regaddr, &bit, NVIC_ENA_OFFSET) == OK)
    {
      if (irq >= MCXW72_IRQ_EXTINT)
        {
          putreg32(bit, regaddr);
        }
      else
        {
          regval  = getreg32(regaddr);
          regval |= bit;
          putreg32(regval, regaddr);
        }
    }
}

void arm_ack_irq(int irq)
{
  if (irq >= MCXW72_IRQ_EXTINT && irq < NR_IRQS)
    {
      int n = irq - MCXW72_IRQ_EXTINT;
      putreg32((uint32_t)1u << (n & 0x1f), NVIC_IRQ_CLRPEND(n));
    }
}

#ifdef CONFIG_ARCH_IRQPRIO
int up_prioritize_irq(int irq, int priority)
{
  uintptr_t regaddr;
  uint32_t regval;
  int shift;

  DEBUGASSERT(irq >= MCXW72_IRQ_MEMFAULT && irq < NR_IRQS &&
              (unsigned)priority <= NVIC_SYSH_PRIORITY_MIN);

  if (irq < MCXW72_IRQ_EXTINT)
    {
      regaddr = NVIC_SYSH_PRIORITY(irq);
      irq    -= 4;
    }
  else
    {
      irq    -= MCXW72_IRQ_EXTINT;
      regaddr = NVIC_IRQ_PRIORITY(irq);
    }

  regval  = getreg32(regaddr);
  shift   = ((irq & 3) << 3);
  regval &= ~(0xffu << shift);
  regval |= ((uint32_t)priority << shift);
  putreg32(regval, regaddr);
  return OK;
}
#endif
