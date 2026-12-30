using System;
using Antmicro.Renode.Core;
using Antmicro.Renode.Core.Structure.Registers;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Time;

namespace Antmicro.Renode.Peripherals.Timers
{
    // Hardware-accurate NXP MCXW727C 32.768 kHz RTC peripheral model (PERI_RTC.h).
    // Supports TSR (1 Hz), TPR, TAR alarm (AlarmIRQ -> nvic@32), CR (SWR),
    // SR (TIF/TOF/TAF/TCE), LR, IER (TAIE/TSIE), and preserves TSR across
    // soft/WDOG resets when TCE is enabled (VBAT retention semantics).
    public class NXP_RTC : BasicDoubleWordPeripheral, IKnownSize
    {
        public NXP_RTC(IMachine machine) : base(machine)
        {
            AlarmIRQ = new GPIO();
            SecondsIRQ = new GPIO();

            secTimer = new LimitTimer(
                machine.ClockSource,
                1,
                this,
                "nxp_rtc_1hz",
                limit: 1,
                direction: Direction.Ascending,
                enabled: false,
                eventEnabled: true,
                workMode: WorkMode.Periodic);
            secTimer.LimitReached += OnSecondTick;

            // Cold power-on defaults (TIF=1, TCE=0)
            tsr = 0u;
            tpr = 0u;
            tar = 0u;
            tcr = 0u;
            cr = 0u;
            lr = 0xFFu;
            ier = 0u;
            tif = true;
            tof = false;
            taf = false;
            tce = false;

            DefineRegisters();
        }

        public GPIO AlarmIRQ { get; }
        public GPIO SecondsIRQ { get; }
        public long Size => 0x1000;
        public uint Seconds => tsr;
        public bool IsEnabled => tce;

        public override void Reset()
        {
            // VBAT-domain RTC retains TSR and TCE across warm/WDOG resets!
            // Clear interrupt enables cleanly while keeping running time.
            ier = 0u;
            taf = false;
            secTimer.Enabled = tce;
            UpdateInterrupts();
        }

        private void SoftwareReset()
        {
            tsr = 0u;
            tpr = 0u;
            tar = 0u;
            tcr = 0u;
            ier = 0u;
            tif = true;
            tof = false;
            taf = false;
            tce = false;
            secTimer.Enabled = false;
            UpdateInterrupts();
        }

        private void OnSecondTick()
        {
            if (!tce)
            {
                return;
            }
            tsr++;
            if (tsr == 0u)
            {
                tof = true;
            }
            if (tar != 0u && tsr == tar)
            {
                taf = true;
            }
            UpdateInterrupts();
        }

        private void UpdateInterrupts()
        {
            bool taie = (ier & (1u << 2)) != 0u;
            bool tsie = (ier & (1u << 4)) != 0u;
            AlarmIRQ.Set(taf && taie);
            SecondsIRQ.Set(tsie && tce);
        }

        private void DefineRegisters()
        {
            Registers.TSR.Define(this)
                .WithValueField(0, 32, name: "TSR",
                    valueProviderCallback: _ => tsr,
                    writeCallback: (_, val) =>
                    {
                        if (!tce)
                        {
                            tsr = (uint)val;
                            tif = false;
                            tof = false;
                        }
                    });

            Registers.TPR.Define(this)
                .WithValueField(0, 32, name: "TPR",
                    valueProviderCallback: _ => tpr,
                    writeCallback: (_, val) =>
                    {
                        if (!tce)
                        {
                            tpr = (uint)val & 0xFFFFu;
                        }
                    });

            Registers.TAR.Define(this)
                .WithValueField(0, 32, name: "TAR",
                    valueProviderCallback: _ => tar,
                    writeCallback: (_, val) =>
                    {
                        tar = (uint)val;
                        // Writing TAR clears TAF per NXP RTC RM
                        taf = false;
                        UpdateInterrupts();
                    });

            Registers.TCR.Define(this)
                .WithValueField(0, 32, name: "TCR",
                    valueProviderCallback: _ => tcr,
                    writeCallback: (_, val) => tcr = (uint)val);

            Registers.CR.Define(this)
                .WithValueField(0, 32, name: "CR",
                    valueProviderCallback: _ => cr,
                    writeCallback: (_, val) =>
                    {
                        uint v = (uint)val;
                        if ((v & 1u) != 0u)
                        {
                            SoftwareReset();
                        }
                        cr = v;
                    });

            Registers.SR.Define(this)
                .WithValueField(0, 32, name: "SR",
                    valueProviderCallback: _ =>
                    {
                        uint v = 0u;
                        if (tif) v |= (1u << 0);
                        if (tof) v |= (1u << 1);
                        if (taf) v |= (1u << 2);
                        if (tce) v |= (1u << 4);
                        return v;
                    },
                    writeCallback: (_, val) =>
                    {
                        tce = ((uint)val & (1u << 4)) != 0u;
                        secTimer.Enabled = tce;
                        UpdateInterrupts();
                    });

            Registers.LR.Define(this)
                .WithValueField(0, 32, name: "LR",
                    valueProviderCallback: _ => lr,
                    writeCallback: (_, val) => lr = (uint)val);

            Registers.IER.Define(this)
                .WithValueField(0, 32, name: "IER",
                    valueProviderCallback: _ => ier,
                    writeCallback: (_, val) =>
                    {
                        ier = (uint)val;
                        UpdateInterrupts();
                    });
        }

        private readonly LimitTimer secTimer;
        private uint tsr;
        private uint tpr;
        private uint tar;
        private uint tcr;
        private uint cr;
        private uint lr;
        private uint ier;
        private bool tif;
        private bool tof;
        private bool taf;
        private bool tce;

        private enum Registers
        {
            TSR = 0x00,
            TPR = 0x04,
            TAR = 0x08,
            TCR = 0x0C,
            CR  = 0x10,
            SR  = 0x14,
            LR  = 0x18,
            IER = 0x1C,
        }
    }
}
