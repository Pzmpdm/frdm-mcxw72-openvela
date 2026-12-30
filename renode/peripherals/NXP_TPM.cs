using System;
using Antmicro.Renode.Core;
using Antmicro.Renode.Core.Structure.Registers;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.Bus;
using Antmicro.Renode.Time;

namespace Antmicro.Renode.Peripherals.Timers
{
    // NXP MCX W72 32-bit Timer/PWM Module (TPM0 / TPM1, PERI_TPM.h).
    // Models VERID, PARAM, GLOBAL (soft reset), SC (CMOD/PS/CPWMS/TOIE/TOF),
    // CNT, MOD, STATUS, 6x (CnSC, CnV), COMBINE, TRIG, POL, FILTER, QDCTRL, CONF.
    public class NXP_TPM : BasicDoubleWordPeripheral, IKnownSize
    {
        public NXP_TPM(IMachine machine, ulong frequency = 16000000) : base(machine)
        {
            baseFrequency = frequency;
            IRQ = new GPIO();

            counter = new LimitTimer(
                machine.ClockSource,
                frequency,
                this,
                "nxp_tpm",
                limit: uint.MaxValue,
                direction: Direction.Ascending,
                enabled: false,
                eventEnabled: true,
                workMode: WorkMode.Periodic,
                divider: 1);
            counter.LimitReached += OnOverflow;

            cnsc = new uint[ChannelCount];
            cnv = new uint[ChannelCount];

            DefineRegisters();
            Reset();
        }

        public GPIO IRQ { get; }
        public long Size => 0x1000;

        public bool IsRunning => cmod == 1u;
        public uint PrescalerBits => prescaler;
        public uint PrescalerDivisor => 1u << (int)prescaler;
        public uint Modulo => modulo;
        public uint GetCnSC(int ch) => (ch >= 0 && ch < ChannelCount) ? cnsc[ch] : 0u;
        public uint GetCnV(int ch) => (ch >= 0 && ch < ChannelCount) ? cnv[ch] : 0u;

        public override void Reset()
        {
            base.Reset();
            SoftwareReset();
        }

        private void SoftwareReset()
        {
            counter.Reset();
            counter.Enabled = false;
            counter.Divider = 1;
            counter.Limit = uint.MaxValue;
            cmod = 0u;
            prescaler = 0u;
            cpwms = false;
            toie = false;
            tof = false;
            dma = false;
            modulo = 0u;
            combine = 0u;
            trig = 0u;
            pol = 0u;
            filter = 0u;
            qdctrl = 0u;
            conf = 0u;
            for (int i = 0; i < ChannelCount; i++)
            {
                cnsc[i] = 0u;
                cnv[i] = 0u;
            }
            UpdateInterrupt();
        }

        private void OnOverflow()
        {
            tof = true;
            UpdateInterrupt();
        }

        private void UpdateTimer()
        {
            counter.Divider = 1u << (int)prescaler;
            counter.Limit = (modulo == 0u) ? 0xFFFFFFFFu : modulo;
            counter.Enabled = (cmod == 1u);
        }

        private void UpdateInterrupt()
        {
            bool active = (tof && toie);
            for (int i = 0; i < ChannelCount; i++)
            {
                if (((cnsc[i] & 0xC0u) == 0xC0u))
                {
                    active = true;
                }
            }
            IRQ.Set(active);
        }

        private void DefineRegisters()
        {
            Registers.VERID.Define(this, 0x05000007u)
                .WithValueField(0, 32, FieldMode.Read, name: "VERID",
                    valueProviderCallback: _ => 0x05000007u);

            Registers.PARAM.Define(this, 0x00040006u)
                .WithValueField(0, 32, FieldMode.Read, name: "PARAM",
                    valueProviderCallback: _ => 0x00040006u);

            Registers.GLOBAL.Define(this)
                .WithFlag(0, name: "NOUPDATE")
                .WithFlag(1, name: "RST",
                    writeCallback: (_, val) =>
                    {
                        if (val)
                        {
                            SoftwareReset();
                        }
                    })
                .WithReservedBits(2, 30);

            Registers.SC.Define(this)
                .WithValueField(0, 3, name: "PS",
                    valueProviderCallback: _ => prescaler,
                    writeCallback: (_, val) => prescaler = (uint)val)
                .WithValueField(3, 2, name: "CMOD",
                    valueProviderCallback: _ => cmod,
                    writeCallback: (_, val) => cmod = (uint)val)
                .WithFlag(5, name: "CPWMS",
                    valueProviderCallback: _ => cpwms,
                    writeCallback: (_, val) => cpwms = val)
                .WithFlag(6, name: "TOIE",
                    valueProviderCallback: _ => toie,
                    writeCallback: (_, val) => toie = val)
                .WithFlag(7, FieldMode.Read | FieldMode.WriteOneToClear, name: "TOF",
                    valueProviderCallback: _ => tof,
                    writeCallback: (_, val) => { if (val) tof = false; })
                .WithFlag(8, name: "DMA",
                    valueProviderCallback: _ => dma,
                    writeCallback: (_, val) => dma = val)
                .WithReservedBits(9, 23)
                .WithWriteCallback((_, __) =>
                {
                    UpdateTimer();
                    UpdateInterrupt();
                });

            Registers.CNT.Define(this)
                .WithValueField(0, 32, name: "COUNT",
                    valueProviderCallback: _ => (uint)counter.Value,
                    writeCallback: (_, __) => counter.Value = 0);

            Registers.MOD.Define(this)
                .WithValueField(0, 32, name: "MOD",
                    valueProviderCallback: _ => modulo,
                    writeCallback: (_, val) =>
                    {
                        modulo = (uint)val;
                        UpdateTimer();
                    });

            Registers.STATUS.Define(this)
                .WithValueField(0, 6, FieldMode.Read | FieldMode.WriteOneToClear, name: "CHF",
                    valueProviderCallback: _ =>
                    {
                        uint m = 0u;
                        for (int i = 0; i < ChannelCount; i++)
                        {
                            if ((cnsc[i] & 0x80u) != 0u) m |= (1u << i);
                        }
                        return m;
                    },
                    writeCallback: (_, val) =>
                    {
                        for (int i = 0; i < ChannelCount; i++)
                        {
                            if (((uint)val & (1u << i)) != 0u) cnsc[i] &= ~0x80u;
                        }
                    })
                .WithReservedBits(6, 2)
                .WithFlag(8, FieldMode.Read | FieldMode.WriteOneToClear, name: "TOF",
                    valueProviderCallback: _ => tof,
                    writeCallback: (_, val) => { if (val) tof = false; })
                .WithReservedBits(9, 23)
                .WithWriteCallback((_, __) => UpdateInterrupt());

            for (int ch = 0; ch < ChannelCount; ch++)
            {
                int idx = ch;
                long cnscOff = 0x20 + idx * 8;
                long cnvOff = 0x24 + idx * 8;

                RegistersCollection.DefineRegister(cnscOff)
                    .WithValueField(0, 32, name: $"C{idx}SC",
                        valueProviderCallback: _ => cnsc[idx],
                        writeCallback: (_, val) =>
                        {
                            uint v = (uint)val;
                            // CHF (bit 7) is W1C
                            bool clearChf = (v & 0x80u) != 0u;
                            uint prevChf = clearChf ? 0u : (cnsc[idx] & 0x80u);
                            cnsc[idx] = (v & ~0x80u) | prevChf;
                            UpdateInterrupt();
                        });

                RegistersCollection.DefineRegister(cnvOff)
                    .WithValueField(0, 32, name: $"C{idx}V",
                        valueProviderCallback: _ => cnv[idx],
                        writeCallback: (_, val) => cnv[idx] = (uint)val);
            }

            Registers.COMBINE.Define(this)
                .WithValueField(0, 32, name: "COMBINE",
                    valueProviderCallback: _ => combine,
                    writeCallback: (_, val) => combine = (uint)val);

            Registers.TRIG.Define(this)
                .WithValueField(0, 32, name: "TRIG",
                    valueProviderCallback: _ => trig,
                    writeCallback: (_, val) => trig = (uint)val);

            Registers.POL.Define(this)
                .WithValueField(0, 32, name: "POL",
                    valueProviderCallback: _ => pol,
                    writeCallback: (_, val) => pol = (uint)val);

            Registers.FILTER.Define(this)
                .WithValueField(0, 32, name: "FILTER",
                    valueProviderCallback: _ => filter,
                    writeCallback: (_, val) => filter = (uint)val);

            Registers.QDCTRL.Define(this)
                .WithValueField(0, 32, name: "QDCTRL",
                    valueProviderCallback: _ => qdctrl,
                    writeCallback: (_, val) => qdctrl = (uint)val);

            Registers.CONF.Define(this)
                .WithValueField(0, 32, name: "CONF",
                    valueProviderCallback: _ => conf,
                    writeCallback: (_, val) => conf = (uint)val);
        }

        private const int ChannelCount = 6;
        private readonly ulong baseFrequency;
        private readonly LimitTimer counter;
        private readonly uint[] cnsc;
        private readonly uint[] cnv;

        private uint cmod;
        private uint prescaler;
        private bool cpwms;
        private bool toie;
        private bool tof;
        private bool dma;
        private uint modulo;
        private uint combine;
        private uint trig;
        private uint pol;
        private uint filter;
        private uint qdctrl;
        private uint conf;

        private enum Registers
        {
            VERID   = 0x00,
            PARAM   = 0x04,
            GLOBAL  = 0x08,
            SC      = 0x10,
            CNT     = 0x14,
            MOD     = 0x18,
            STATUS  = 0x1C,
            COMBINE = 0x64,
            TRIG    = 0x6C,
            POL     = 0x70,
            FILTER  = 0x78,
            QDCTRL  = 0x80,
            CONF    = 0x84,
        }
    }
}
