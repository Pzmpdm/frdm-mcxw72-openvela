using System;
using Antmicro.Renode.Core;
using Antmicro.Renode.Core.Structure.Registers;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Time;

namespace Antmicro.Renode.Peripherals.Timers
{
    // NXP MCX W72 32-bit Low-Power Timer (LPTMR0 / LPTMR1, PERI_LPTMR.h).
    // Supports full 32-bit CMR/CNR, PBYP prescaler bypass (divider=1), TFC free-running mode,
    // and TCF/TIE interrupt generation.
    public class NXP_LPTMR : BasicDoubleWordPeripheral, IKnownSize
    {
        public NXP_LPTMR(IMachine machine, ulong frequency = 32768) : base(machine)
        {
            innerTimer = new ComparingTimer(
                machine.ClockSource,
                frequency,
                this,
                "nxp_lptmr",
                limit: uint.MaxValue,
                direction: Direction.Ascending,
                enabled: false,
                eventEnabled: true,
                workMode: WorkMode.Periodic,
                compare: uint.MaxValue,
                divider: 2);

            innerTimer.CompareReached += OnCompareReached;
            IRQ = new GPIO();
            DefineRegisters();
            Reset();
        }

        public GPIO IRQ { get; }
        public long Size => 0x1000;

        public override void Reset()
        {
            base.Reset();
            innerTimer.Reset();
            innerTimer.Compare = uint.MaxValue;
            innerTimer.Divider = 2;
            prescaleValue = 0;
            prescalerBypass = false;
            compareValue = 0;
            latchedCounter = 0;
            UpdateInterrupt();
        }

        private void OnCompareReached()
        {
            compareFlag.Value = true;
            if (!freeRunningCounter.Value)
            {
                innerTimer.Value = 0;
            }
            UpdateInterrupt();
        }

        private void UpdateDivider()
        {
            innerTimer.Divider = prescalerBypass ? 1u : (1u << (int)(prescaleValue + 1));
        }

        private void UpdateInterrupt()
        {
            IRQ.Set(compareFlag.Value && interruptEnable.Value);
        }

        private void DefineRegisters()
        {
            Registers.CSR.Define(this)
                .WithFlag(0, out enabled, name: "TEN", changeCallback: (_, value) =>
                {
                    if (value)
                    {
                        UpdateDivider();
                        innerTimer.Compare = compareValue == 0 ? 1u : compareValue;
                        innerTimer.Enabled = true;
                    }
                    else
                    {
                        innerTimer.Enabled = false;
                        innerTimer.Value = 0;
                        compareFlag.Value = false;
                    }
                })
                .WithTaggedFlag("TMS", 1)
                .WithFlag(2, out freeRunningCounter, name: "TFC")
                .WithTaggedFlag("TPP", 3)
                .WithTag("TPS", 4, 2)
                .WithFlag(6, out interruptEnable, name: "TIE")
                .WithFlag(7, out compareFlag, FieldMode.Read | FieldMode.WriteOneToClear, name: "TCF")
                .WithTaggedFlag("TDRE", 8)
                .WithReservedBits(9, 23)
                .WithWriteCallback((_, __) => UpdateInterrupt());

            Registers.PSR.Define(this)
                .WithTag("PCS", 0, 2)
                .WithFlag(2, name: "PBYP",
                    valueProviderCallback: _ => prescalerBypass,
                    changeCallback: (_, value) =>
                    {
                        if (!enabled.Value)
                        {
                            prescalerBypass = value;
                        }
                    })
                .WithValueField(3, 4, name: "PRESCALE",
                    valueProviderCallback: _ => prescaleValue,
                    changeCallback: (_, value) =>
                    {
                        if (!enabled.Value)
                        {
                            prescaleValue = (uint)value;
                        }
                    })
                .WithReservedBits(7, 25)
                .WithWriteCallback((_, __) => UpdateDivider());

            Registers.CMR.Define(this)
                .WithValueField(0, 32, name: "COMPARE",
                    valueProviderCallback: _ => compareValue,
                    writeCallback: (_, value) =>
                    {
                        if (!enabled.Value || compareFlag.Value)
                        {
                            compareValue = (uint)value;
                            innerTimer.Compare = compareValue == 0 ? 1u : compareValue;
                        }
                    });

            // Writing any value latches current counter into CNR
            Registers.CNR.Define(this)
                .WithValueField(0, 32, name: "COUNTER",
                    writeCallback: (_, __) => latchedCounter = (uint)innerTimer.Value,
                    valueProviderCallback: _ => latchedCounter);
        }

        private IFlagRegisterField enabled;
        private IFlagRegisterField freeRunningCounter;
        private IFlagRegisterField interruptEnable;
        private IFlagRegisterField compareFlag;

        private bool prescalerBypass;
        private uint prescaleValue;
        private uint compareValue;
        private uint latchedCounter;

        private readonly ComparingTimer innerTimer;

        private enum Registers
        {
            CSR = 0x0,
            PSR = 0x4,
            CMR = 0x8,
            CNR = 0xC,
        }
    }
}
