using System;
using System.Collections.Generic;
using Antmicro.Renode.Core;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.Bus;

namespace Antmicro.Renode.Peripherals.GPIOPort
{
    // NXP MCX W72 RGPIO controller (MCXW727C PERI_GPIO.h).
    // Supports PDOR/PSOR/PCOR/PTOR/PDIR/PDDR/PIDR, byte-wise PDR[0..31],
    // per-pin ICR[0..31], ISFR[0..1], LED outputs, Button inputs, and NVIC IRQs.
    public class NXP_RGPIO : BaseGPIOPort, IDoubleWordPeripheral, IBytePeripheral, IKnownSize
    {
        public NXP_RGPIO(IMachine machine, int numberOfPins = 32) : base(machine, numberOfPins)
        {
            this.numberOfPins = Math.Min(numberOfPins, 32);
            IRQ0 = new GPIO();
            IRQ1 = new GPIO();
            icr = new uint[32];
            Reset();
        }

        public long Size => 0x1000;

        public GPIO IRQ0 { get; }
        public GPIO IRQ1 { get; }

        public override void Reset()
        {
            base.Reset();
            pdor = 0;
            pddr = 0;
            pidr = 0;
            lockReg = 0;
            pcns = 0;
            icns = 0;
            pcnp = 0;
            icnp = 0;
            externalInputState = 0;
            isfr0 = 0;
            isfr1 = 0;
            Array.Clear(icr, 0, icr.Length);
            UpdateOutputs();
            UpdateInterrupts();
        }

        public override void OnGPIO(int number, bool value)
        {
            if (number < 0 || number >= numberOfPins)
            {
                this.Log(LogLevel.Warning, "Invalid GPIO input pin {0}", number);
                return;
            }

            uint mask = 1u << number;
            bool prev = (externalInputState & mask) != 0;
            base.OnGPIO(number, value);

            if (value)
            {
                externalInputState |= mask;
            }
            else
            {
                externalInputState &= ~mask;
            }

            CheckPinInterrupt(number, prev, value);
        }

        public uint ReadDoubleWord(long offset)
        {
            switch ((Registers)offset)
            {
                case Registers.VERID:
                    return 0x02000000u;
                case Registers.PARAM:
                    return 0x00000000u;
                case Registers.LOCK:
                    return lockReg;
                case Registers.PCNS:
                    return pcns;
                case Registers.ICNS:
                    return icns;
                case Registers.PCNP:
                    return pcnp;
                case Registers.ICNP:
                    return icnp;
                case Registers.PDOR:
                    return pdor;
                case Registers.PSOR:
                case Registers.PCOR:
                case Registers.PTOR:
                    return 0;
                case Registers.PDIR:
                    return GetEffectiveInput();
                case Registers.PDDR:
                    return pddr;
                case Registers.PIDR:
                    return pidr;
                case Registers.ISFR0:
                    return isfr0;
                case Registers.ISFR1:
                    return isfr1;
                default:
                    if (offset >= (long)Registers.PDR0 && offset < (long)Registers.PDR0 + 32)
                    {
                        uint result = 0;
                        int basePin = (int)(offset - (long)Registers.PDR0);
                        uint pdir = GetEffectiveInput();
                        for (int i = 0; i < 4 && (basePin + i) < 32; i++)
                        {
                            uint bit = (pdir >> (basePin + i)) & 1u;
                            result |= bit << (i * 8);
                        }
                        return result;
                    }
                    if (offset >= (long)Registers.ICR0 && offset < (long)Registers.ICR0 + 128)
                    {
                        int pin = (int)((offset - (long)Registers.ICR0) / 4);
                        uint val = icr[pin] & ~(1u << 24);
                        if (((isfr0 | isfr1) & (1u << pin)) != 0)
                        {
                            val |= (1u << 24);
                        }
                        return val;
                    }
                    this.Log(LogLevel.Noisy, "Unhandled read at offset 0x{0:X}", offset);
                    return 0;
            }
        }

        public void WriteDoubleWord(long offset, uint value)
        {
            switch ((Registers)offset)
            {
                case Registers.LOCK:
                    lockReg = value;
                    break;
                case Registers.PCNS:
                    pcns = value;
                    break;
                case Registers.ICNS:
                    icns = value;
                    break;
                case Registers.PCNP:
                    pcnp = value;
                    break;
                case Registers.ICNP:
                    icnp = value;
                    break;
                case Registers.PDOR:
                    pdor = value;
                    UpdateOutputs();
                    break;
                case Registers.PSOR:
                    pdor |= value;
                    UpdateOutputs();
                    break;
                case Registers.PCOR:
                    pdor &= ~value;
                    UpdateOutputs();
                    break;
                case Registers.PTOR:
                    pdor ^= value;
                    UpdateOutputs();
                    break;
                case Registers.PDDR:
                    pddr = value;
                    UpdateOutputs();
                    break;
                case Registers.PIDR:
                    pidr = value;
                    break;
                case Registers.GICLR:
                {
                    uint pinMask = value & 0xFFFFu;
                    uint cfg = value & 0xFFFF0000u;
                    for (int pin = 0; pin < 16; pin++)
                    {
                        if ((pinMask & (1u << pin)) != 0)
                        {
                            icr[pin] = (icr[pin] & 0x0000FFFFu) | cfg;
                        }
                    }
                    break;
                }
                case Registers.GICHR:
                {
                    uint pinMask = value & 0xFFFFu;
                    uint cfg = value & 0xFFFF0000u;
                    for (int pin = 0; pin < 16; pin++)
                    {
                        if ((pinMask & (1u << pin)) != 0)
                        {
                            icr[pin + 16] = (icr[pin + 16] & 0x0000FFFFu) | cfg;
                        }
                    }
                    break;
                }
                case Registers.ISFR0:
                    isfr0 &= ~value;
                    UpdateInterrupts();
                    break;
                case Registers.ISFR1:
                    isfr1 &= ~value;
                    UpdateInterrupts();
                    break;
                default:
                    if (offset >= (long)Registers.PDR0 && offset < (long)Registers.PDR0 + 32)
                    {
                        int basePin = (int)(offset - (long)Registers.PDR0);
                        for (int i = 0; i < 4 && (basePin + i) < 32; i++)
                        {
                            byte b = (byte)((value >> (i * 8)) & 0xFF);
                            if ((b & 1) != 0)
                            {
                                pdor |= (1u << (basePin + i));
                            }
                            else
                            {
                                pdor &= ~(1u << (basePin + i));
                            }
                        }
                        UpdateOutputs();
                        return;
                    }
                    if (offset >= (long)Registers.ICR0 && offset < (long)Registers.ICR0 + 128)
                    {
                        int pin = (int)((offset - (long)Registers.ICR0) / 4);
                        if ((value & (1u << 24)) != 0)
                        {
                            isfr0 &= ~(1u << pin);
                            isfr1 &= ~(1u << pin);
                        }
                        icr[pin] = value & ~(1u << 24);
                        UpdateInterrupts();
                        return;
                    }
                    this.Log(LogLevel.Noisy, "Unhandled write 0x{0:X} at offset 0x{1:X}", value, offset);
                    break;
            }
        }

        public byte ReadByte(long offset)
        {
            if (offset >= (long)Registers.PDR0 && offset < (long)Registers.PDR0 + 32)
            {
                int pin = (int)(offset - (long)Registers.PDR0);
                return (byte)((GetEffectiveInput() >> pin) & 1u);
            }
            uint word = ReadDoubleWord(offset & ~3L);
            return (byte)((word >> (int)((offset & 3L) * 8)) & 0xFF);
        }

        public void WriteByte(long offset, byte value)
        {
            if (offset >= (long)Registers.PDR0 && offset < (long)Registers.PDR0 + 32)
            {
                int pin = (int)(offset - (long)Registers.PDR0);
                if ((value & 1) != 0)
                {
                    pdor |= (1u << pin);
                }
                else
                {
                    pdor &= ~(1u << pin);
                }
                UpdateOutputs();
                return;
            }
            this.Log(LogLevel.Noisy, "Unhandled byte write 0x{0:X} at offset 0x{1:X}", value, offset);
        }

        private uint GetEffectiveInput()
        {
            // Output pins reflect PDOR; input pins reflect external input unless disabled in PIDR.
            uint inputs = externalInputState & ~pidr;
            return (pdor & pddr) | (inputs & ~pddr);
        }

        private void UpdateOutputs()
        {
            for (int i = 0; i < numberOfPins; i++)
            {
                uint mask = 1u << i;
                if ((pddr & mask) != 0 && Connections.ContainsKey(i))
                {
                    Connections[i].Set((pdor & mask) != 0);
                }
            }
        }

        private void CheckPinInterrupt(int pin, bool prev, bool curr)
        {
            uint irqc = (icr[pin] >> 16) & 0xFu;
            bool trigger = false;
            switch (irqc)
            {
                case 0x8: // Logic 0
                    trigger = !curr;
                    break;
                case 0x9: // Rising edge
                    trigger = !prev && curr;
                    break;
                case 0xA: // Falling edge
                    trigger = prev && !curr;
                    break;
                case 0xB: // Either edge
                    trigger = prev != curr;
                    break;
                case 0xC: // Logic 1
                    trigger = curr;
                    break;
            }
            if (trigger)
            {
                uint irqs = (icr[pin] >> 20) & 0x1u;
                if (irqs == 0)
                {
                    isfr0 |= (1u << pin);
                }
                else
                {
                    isfr1 |= (1u << pin);
                }
                UpdateInterrupts();
            }
        }

        private void UpdateInterrupts()
        {
            IRQ0.Set(isfr0 != 0);
            IRQ1.Set(isfr1 != 0);
        }

        private readonly int numberOfPins;
        private readonly uint[] icr;
        private uint pdor;
        private uint pddr;
        private uint pidr;
        private uint lockReg;
        private uint pcns;
        private uint icns;
        private uint pcnp;
        private uint icnp;
        private uint externalInputState;
        private uint isfr0;
        private uint isfr1;

        private enum Registers : long
        {
            VERID = 0x00,
            PARAM = 0x04,
            LOCK  = 0x0C,
            PCNS  = 0x10,
            ICNS  = 0x14,
            PCNP  = 0x18,
            ICNP  = 0x1C,
            PDOR  = 0x40,
            PSOR  = 0x44,
            PCOR  = 0x48,
            PTOR  = 0x4C,
            PDIR  = 0x50,
            PDDR  = 0x54,
            PIDR  = 0x58,
            PDR0  = 0x60,
            ICR0  = 0x80,
            GICLR = 0x100,
            GICHR = 0x104,
            ISFR0 = 0x120,
            ISFR1 = 0x124
        }
    }
}
