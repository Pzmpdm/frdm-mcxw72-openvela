using System;
using Antmicro.Renode.Core;
using Antmicro.Renode.Core.Structure.Registers;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Time;

namespace Antmicro.Renode.Peripherals.Timers
{
    // NXP MCXW727C 32.768 kHz RTC peripheral model (PERI_RTC.h).
    // Uses a 32,768 Hz LimitTimer (limit=32768) so TPR exposes live 15-bit
    // sub-second prescaler progression (0..32767), TSR increments at 1 Hz,
    // TAR triggers AlarmIRQ (nvic@32), SecondsIRQ (nvic@33) pulses on each
    // 1 Hz tick when TSIE is enabled, and TSR/TCE are retained across
    // warm/WDOG resets (VBAT domain semantics).
    public class NXP_RTC : BasicDoubleWordPeripheral, IKnownSize
    {
        public NXP_RTC(IMachine machine) : base(machine)
        {
            AlarmIRQ = new GPIO();
            SecondsIRQ = new GPIO();

            prescalerTimer = new LimitTimer(
                machine.ClockSource,
                32768,
                this,
                "nxp_rtc_32k",
                limit: 32768,
                direction: Direction.Ascending,
                enabled: false,
                eventEnabled: true,
                workMode: WorkMode.Periodic);
            prescalerTimer.LimitReached += OnSecondTick;

            // Cold power-on defaults per MCXW727C RM (TIF=1, TCE=0, IER=0x7)
            tsr = 0u;
            tar = 0u;
            tcr = 0u;
            cr = 0u;
            lr = 0xFFu;
            ier = 0x7u;
            tif = true;
            tof = false;
            taf = false;
            tce = false;
            ForceBoundaryAdvanceOnNextTar = false;
            ForceUnstableTsrAfterNextTar = false;
            unstableTsrReadsLeft = 0;
            unstableTsrCounter = 0u;

            DefineRegisters();
        }

        public GPIO AlarmIRQ { get; }
        public GPIO SecondsIRQ { get; }
        public long Size => 0x1000;
        public uint Seconds => tsr;
        public uint Prescaler => (uint)(prescalerTimer.Value & 0x7FFFu);
        public bool IsEnabled => tce;

        // Deterministic fault-injection hook for M-03 boundary-race testing:
        // when true, the next non-zero TAR write advances TSR to TAR immediately
        // as TAR latches (leaving TAF=0), reproducing an async 32.768 kHz tick
        // crossing right before TAR write completes.
        public bool ForceBoundaryAdvanceOnNextTar { get; set; }

        // Deterministic fault-injection hook for R2-M03 post-TAR unstable TSR
        // testing: when true, the next non-zero TAR write causes the subsequent
        // 40 TSR reads to return distinct values so double-read stability fails
        // with -ETIMEDOUT and the driver must disarm TAIE/TAR.
        public bool ForceUnstableTsrAfterNextTar { get; set; }

        public override void Reset()
        {
            // VBAT-domain RTC retains TSR, prescaler progress, and TCE across
            // warm/WDOG resets while clearing interrupt enables.
            ier = 0u;
            taf = false;
            prescalerTimer.Enabled = tce;
            UpdateInterrupts();
        }

        private void SoftwareReset()
        {
            tsr = 0u;
            tar = 0u;
            tcr = 0u;
            ier = 0x7u;
            tif = true;
            tof = false;
            taf = false;
            tce = false;
            prescalerTimer.Enabled = false;
            prescalerTimer.Value = 0;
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
            if ((ier & (1u << 4)) != 0u)
            {
                SecondsIRQ.Blink();
            }
        }

        private void UpdateInterrupts()
        {
            bool tiie = (ier & (1u << 0)) != 0u;
            bool toie = (ier & (1u << 1)) != 0u;
            bool taie = (ier & (1u << 2)) != 0u;
            AlarmIRQ.Set((tif && tiie) || (tof && toie) || (taf && taie));
            if ((ier & (1u << 4)) == 0u || !tce)
            {
                SecondsIRQ.Unset();
            }
        }

        private void DefineRegisters()
        {
            Registers.TSR.Define(this)
                .WithValueField(0, 32, name: "TSR",
                    valueProviderCallback: _ =>
                    {
                        if (unstableTsrReadsLeft > 0)
                        {
                            unstableTsrReadsLeft--;
                            unstableTsrCounter++;
                            return tsr + unstableTsrCounter;
                        }
                        return tsr;
                    },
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
                    valueProviderCallback: _ => (uint)(prescalerTimer.Value & 0x7FFFu),
                    writeCallback: (_, val) =>
                    {
                        if (!tce)
                        {
                            prescalerTimer.Value = (uint)val & 0x7FFFu;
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
                        if (ForceBoundaryAdvanceOnNextTar && tar != 0u && tce)
                        {
                            ForceBoundaryAdvanceOnNextTar = false;
                            if (tsr < tar)
                            {
                                tsr = tar;
                            }
                        }
                        if (ForceUnstableTsrAfterNextTar && tar != 0u && tce)
                        {
                            ForceUnstableTsrAfterNextTar = false;
                            unstableTsrReadsLeft = 40;
                            unstableTsrCounter = 0u;
                        }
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
                        prescalerTimer.Enabled = tce;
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

        private readonly LimitTimer prescalerTimer;
        private uint tsr;
        private uint tar;
        private uint tcr;
        private uint cr;
        private uint lr;
        private uint ier;
        private bool tif;
        private bool tof;
        private bool taf;
        private bool tce;
        private int unstableTsrReadsLeft;
        private uint unstableTsrCounter;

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
