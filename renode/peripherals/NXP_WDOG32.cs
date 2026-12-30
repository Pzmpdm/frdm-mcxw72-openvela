using System;
using Antmicro.Renode.Core;
using Antmicro.Renode.Core.Structure.Registers;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Time;

namespace Antmicro.Renode.Peripherals.Timers
{
    // Hardware-accurate NXP MCXW727C WDOG32 (WDOG0) peripheral model for Renode.
    // Models unlock (0xD928C520 or 0xC520/0xD928), refresh (0xB480A602 or 0xA602/0xB480),
    // ULK & RCS flags, UPDATE lock, PRES (/256) on 32.768 kHz clock (128 Hz),
    // and triggers machine.RequestReset() on timeout expiry while tracking ResetCount
    // across resets.
    public class NXP_WDOG32 : BasicDoubleWordPeripheral, IKnownSize
    {
        public NXP_WDOG32(IMachine machine, ulong frequency = 32768) : base(machine)
        {
            parentMachine = machine;
            IRQ = new GPIO();
            timer = new LimitTimer(
                machine.ClockSource,
                frequency,
                this,
                "nxp_wdog32",
                limit: 0xFFFFu,
                direction: Direction.Ascending,
                enabled: false,
                eventEnabled: true,
                workMode: WorkMode.OneShot,
                divider: 256);
            timer.LimitReached += OnTimeout;

            DefineRegisters();
            ResetState(resetCounter: false);
        }

        public GPIO IRQ { get; }
        public long Size => 0x1000;
        public int ResetCount => resetCount;
        public bool IsEnabled => enabled;
        public uint TimeoutValue => toval;

        public override void Reset()
        {
            base.Reset();
            ResetState(resetCounter: false);
        }

        private void ResetState(bool resetCounter)
        {
            if (resetCounter)
            {
                resetCount = 0;
            }
            // MCXW727C reset default: EN=1, UPDATE=1, CMD32EN=1, PRES=1, CLK=2, RCS=1
            enabled = true;
            updateAllowed = true;
            cmd32en = true;
            prescaler = true;
            clkSrc = 2u;
            unlocked = false;
            rcs = true;
            irqEn = false;
            irqFlag = false;
            winEn = false;
            toval = 0xFFFFu;
            win = 0u;
            unlockHalfSeen = false;
            refreshHalfSeen = false;
            UpdateTimer();
            IRQ.Set(false);
        }

        private void OnTimeout()
        {
            if (!enabled)
            {
                return;
            }
            irqFlag = true;
            resetCount++;
            this.Log(LogLevel.Warning, "WDOG32> Timeout expired (TOVAL={0}); requesting machine reset (ResetCount={1})",
                toval, resetCount);
            timer.Enabled = false;
            parentMachine.RequestReset();
        }

        private void UpdateTimer()
        {
            timer.Enabled = false;
            timer.Divider = prescaler ? 256u : 1u;
            timer.Limit = (toval == 0u) ? 1u : toval;
            timer.Value = 0;
            timer.Enabled = enabled;
        }

        private void DefineRegisters()
        {
            Registers.CS.Define(this)
                .WithValueField(0, 32, name: "CS",
                    valueProviderCallback: _ =>
                    {
                        uint v = 0u;
                        if (updateAllowed) v |= (1u << 5);
                        if (irqEn)         v |= (1u << 6);
                        if (enabled)       v |= (1u << 7);
                        v |= (clkSrc & 0x3u) << 8;
                        if (rcs)           v |= (1u << 10);
                        if (unlocked)      v |= (1u << 11);
                        if (prescaler)     v |= (1u << 12);
                        if (cmd32en)       v |= (1u << 13);
                        if (irqFlag)       v |= (1u << 14);
                        if (winEn)         v |= (1u << 15);
                        return v;
                    },
                    writeCallback: (_, val) =>
                    {
                        uint v = (uint)val;
                        if ((v & (1u << 14)) != 0u)
                        {
                            irqFlag = false;
                        }
                        if (!unlocked)
                        {
                            this.Log(LogLevel.Warning, "WDOG32> Ignored CS write 0x{0:X} while locked", v);
                            return;
                        }
                        updateAllowed = (v & (1u << 5)) != 0u;
                        irqEn         = (v & (1u << 6)) != 0u;
                        enabled       = (v & (1u << 7)) != 0u;
                        clkSrc        = (v >> 8) & 0x3u;
                        prescaler     = (v & (1u << 12)) != 0u;
                        cmd32en       = (v & (1u << 13)) != 0u;
                        winEn         = (v & (1u << 15)) != 0u;
                        // Writing CS commits and immediately relocks WDOG32
                        unlocked      = false;
                        rcs           = true;
                        UpdateTimer();
                    });

            Registers.CNT.Define(this)
                .WithValueField(0, 32, name: "CNT",
                    valueProviderCallback: _ => (uint)(timer.Value & 0xFFFFu),
                    writeCallback: (_, val) =>
                    {
                        uint v = (uint)val;
                        if (v == 0xD928C520u)
                        {
                            if (updateAllowed)
                            {
                                unlocked = true;
                            }
                            unlockHalfSeen = false;
                            refreshHalfSeen = false;
                        }
                        else if (v == 0xB480A602u)
                        {
                            timer.Value = 0;
                            unlockHalfSeen = false;
                            refreshHalfSeen = false;
                        }
                        else if (v == 0xC520u)
                        {
                            unlockHalfSeen = true;
                        }
                        else if (v == 0xD928u && unlockHalfSeen)
                        {
                            if (updateAllowed)
                            {
                                unlocked = true;
                            }
                            unlockHalfSeen = false;
                        }
                        else if (v == 0xA602u)
                        {
                            refreshHalfSeen = true;
                        }
                        else if (v == 0xB480u && refreshHalfSeen)
                        {
                            timer.Value = 0;
                            refreshHalfSeen = false;
                        }
                    });

            Registers.TOVAL.Define(this)
                .WithValueField(0, 32, name: "TOVAL",
                    valueProviderCallback: _ => toval,
                    writeCallback: (_, val) =>
                    {
                        if (unlocked)
                        {
                            toval = (uint)val & 0xFFFFu;
                        }
                    });

            Registers.WIN.Define(this)
                .WithValueField(0, 32, name: "WIN",
                    valueProviderCallback: _ => win,
                    writeCallback: (_, val) =>
                    {
                        if (unlocked)
                        {
                            win = (uint)val & 0xFFFFu;
                        }
                    });
        }

        private readonly IMachine parentMachine;
        private readonly LimitTimer timer;
        private int resetCount;
        private bool enabled;
        private bool updateAllowed;
        private bool cmd32en;
        private bool prescaler;
        private uint clkSrc;
        private bool unlocked;
        private bool rcs;
        private bool irqEn;
        private bool irqFlag;
        private bool winEn;
        private uint toval;
        private uint win;
        private bool unlockHalfSeen;
        private bool refreshHalfSeen;

        private enum Registers
        {
            CS    = 0x00,
            CNT   = 0x04,
            TOVAL = 0x08,
            WIN   = 0x0C,
        }
    }
}
