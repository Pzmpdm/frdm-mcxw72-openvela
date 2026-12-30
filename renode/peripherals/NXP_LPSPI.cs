using System;
using System.Collections.Generic;
using Antmicro.Renode.Core;
using Antmicro.Renode.Core.Structure;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.Bus;

namespace Antmicro.Renode.Peripherals.SPI
{
    // NXP MCX W72 Low-Power SPI (LPSPI0 / LPSPI1) with proper TCR.CONT (bit 21)
    // continuous chip-select support so multi-byte SPI transactions (e.g., NuttX
    // m25px / LittleFS over GenericSpiFlash) keep CS asserted across TDR writes.
    public class NXP_LPSPI : SimpleContainer<ISPIPeripheral>, IDoubleWordPeripheral, IKnownSize
    {
        public NXP_LPSPI(IMachine machine) : base(machine)
        {
            IRQ = new GPIO();
            rxFifo = new Queue<uint>();
            Reset();
        }

        public GPIO IRQ { get; }
        public long Size => 0x1000;

        public override void Reset()
        {
            FinishActiveTransfer();
            cr = 0;
            cfgr1 = 0;
            ccr = 0;
            fcr = 0;
            tcr = 7;
            rxFifo.Clear();
            IRQ.Unset();
        }

        public uint ReadDoubleWord(long offset)
        {
            switch (offset)
            {
                case 0x00: return 0x02000004; // VERID
                case 0x04: return 0x00040404; // PARAM (4-word TX/RX FIFO, 4 PCS)
                case 0x10: return cr;
                case 0x14:
                {
                    uint sr = (1u << 0); // TDF always ready
                    if (rxFifo.Count > 0)
                    {
                        sr |= (1u << 1); // RDF
                    }
                    return sr;
                }
                case 0x24: return cfgr1;
                case 0x40: return ccr;
                case 0x58: return fcr;
                case 0x5C: return (uint)((rxFifo.Count & 0x7) << 16); // FSR
                case 0x60: return tcr;
                case 0x70: return rxFifo.Count == 0 ? (1u << 1) : 0u; // RSR.RXEMPTY
                case 0x74: return rxFifo.Count > 0 ? rxFifo.Dequeue() : 0u; // RDR
                default: return 0;
            }
        }

        public void WriteDoubleWord(long offset, uint value)
        {
            switch (offset)
            {
                case 0x10: // CR
                    if ((value & (1u << 1)) != 0) // RST
                    {
                        FinishActiveTransfer();
                        rxFifo.Clear();
                        cfgr1 = 0;
                        ccr = 0;
                        fcr = 0;
                        tcr = 7;
                    }
                    if ((value & (1u << 9)) != 0) // RRF
                    {
                        rxFifo.Clear();
                    }
                    cr = value & ~(uint)((1u << 1) | (1u << 8) | (1u << 9));
                    break;

                case 0x24:
                    cfgr1 = value;
                    break;

                case 0x40:
                    ccr = value;
                    break;

                case 0x58:
                    fcr = value;
                    break;

                case 0x60: // TCR
                {
                    bool newCont = (value & (1u << 21)) != 0;
                    int newPcs = (int)((value >> 24) & 0x3u);
                    if (activeDevice != null && (!newCont || newPcs != activePcs))
                    {
                        FinishActiveTransfer();
                    }
                    tcr = value;
                    break;
                }

                case 0x64: // TDR
                    TransmitWord(value);
                    break;

                default:
                    break;
            }
        }

        private void FinishActiveTransfer()
        {
            if (activeDevice != null)
            {
                activeDevice.FinishTransmission();
                activeDevice = null;
                activePcs = -1;
            }
        }

        private void TransmitWord(uint word)
        {
            int pcs = (int)((tcr >> 24) & 0x3u);
            int frameBits = (int)(tcr & 0xFFFu) + 1;
            int nbytes = Math.Max(1, Math.Min(4, (frameBits + 7) / 8));
            bool cont = (tcr & (1u << 21)) != 0;

            if (!TryGetByAddress(pcs, out var dev))
            {
                rxFifo.Enqueue(0xFFFFFFFFu);
                return;
            }

            if (activeDevice != null && activeDevice != dev)
            {
                FinishActiveTransfer();
            }

            uint rxWord = 0;
            for (int i = 0; i < nbytes; i++)
            {
                byte txByte = (byte)((word >> (i * 8)) & 0xFFu);
                byte rxByte = dev.Transmit(txByte);
                rxWord |= ((uint)rxByte << (i * 8));
            }
            rxFifo.Enqueue(rxWord);

            if (cont)
            {
                activeDevice = dev;
                activePcs = pcs;
            }
            else
            {
                dev.FinishTransmission();
                activeDevice = null;
                activePcs = -1;
            }
        }

        private uint cr;
        private uint cfgr1;
        private uint ccr;
        private uint fcr;
        private uint tcr;
        private readonly Queue<uint> rxFifo;
        private ISPIPeripheral activeDevice;
        private int activePcs = -1;
    }
}
