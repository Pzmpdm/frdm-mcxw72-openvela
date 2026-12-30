using System;
using System.Collections.Generic;
using Antmicro.Renode.Core;
using Antmicro.Renode.Core.CAN;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.Bus;

namespace Antmicro.Renode.Peripherals.CAN
{
    // Hardware-accurate NXP MCXW727C FlexCAN0 peripheral model for Renode.
    // Implements MCR/CTRL1/CTRL2/TIMER/RXMGMASK/RX14MASK/RX15MASK/IMASK1/IFLAG1,
    // 32 Classic CAN Message Buffers (0x080..0x27F), and individual RXIMR0..31 (0x880..0x8FF).
    // Supports:
    //   - Faithful RX MB writeback of IDE, RTR, DLC, STD/EXT ID, TIMESTAMP, DATA
    //   - Hardware-accurate RTR TX->RX_EMPTY mailbox transition + same-ID Data response delivery
    //   - Optional TxHold / FlushPendingTx() for deterministic TX mailbox saturation testing
    public class MCXW72_FlexCAN : ICAN, IDoubleWordPeripheral, IKnownSize
    {
        public MCXW72_FlexCAN()
        {
            IRQ = new GPIO();
            mbRam = new uint[MaxMessageBuffers * 4];
            rximr = new uint[MaxMessageBuffers];
            pendingTx = new Queue<int>();
            Reset();
        }

        public GPIO IRQ { get; }
        public long Size => 0x1000;
        public bool TxHold { get; set; }
        public bool FailFreezeAck { get; set; }
        public bool FailFreezeExit { get; set; }
        public event Action<CANMessageFrame> FrameSent;

        public void FlushPendingTx()
        {
            TxHold = false;
            while (pendingTx.Count > 0)
            {
                int mbIdx = pendingTx.Dequeue();
                uint code = (mbRam[mbIdx * 4] >> 24) & 0xFu;
                if (IsNormalMode() && code == MbCodeTxData)
                {
                    CompleteTransmitMailbox(mbIdx);
                }
            }
        }

        public int PendingTxCount => pendingTx.Count;

        public int ActiveRtrMailboxCount
        {
            get
            {
                int count = 0;
                for (int i = 8; i < 16; i++)
                {
                    uint code = (mbRam[i * 4] >> 24) & 0xFu;
                    if (code == MbCodeRxEmpty)
                    {
                        count++;
                    }
                }
                return count;
            }
        }

        public void Reset()
        {
            mcr = McrMdis | McrFrz | McrHalt | McrNotRdy | McrSupv | McrLpmAck | 0x0Fu;
            ctrl1 = 0;
            ctrl2 = 0;
            rxmgmask = 0xFFFFFFFFu;
            rx14mask = 0xFFFFFFFFu;
            rx15mask = 0xFFFFFFFFu;
            imask1 = 0;
            iflag1 = 0;
            cbt = 0;
            fdctrl = 0;
            fdcbt = 0;
            timerCounter = 0;
            TxHold = false;
            FailFreezeAck = false;
            FailFreezeExit = false;
            pendingTx.Clear();
            Array.Clear(mbRam, 0, mbRam.Length);
            for (int i = 0; i < rximr.Length; i++)
            {
                rximr[i] = 0xFFFFFFFFu;
            }
            UpdateInterrupt();
        }

        public uint ReadDoubleWord(long offset)
        {
            if (offset >= MbBaseOffset && offset < MbBaseOffset + (MaxMessageBuffers * 16))
            {
                int wordIdx = (int)((offset - MbBaseOffset) / 4);
                return mbRam[wordIdx];
            }

            if (offset >= RximrBaseOffset && offset < RximrBaseOffset + (MaxMessageBuffers * 4))
            {
                int idx = (int)((offset - RximrBaseOffset) / 4);
                return rximr[idx];
            }

            switch (offset)
            {
                case 0x000: return mcr;
                case 0x004: return ctrl1;
                case 0x008: return (++timerCounter) & 0xFFFFu;
                case 0x010: return rxmgmask;
                case 0x014: return rx14mask;
                case 0x018: return rx15mask;
                case 0x020: return 0u; // ESR1
                case 0x028: return imask1;
                case 0x030: return iflag1;
                case 0x034: return ctrl2;
                case 0x050: return cbt;
                case 0xC00: return fdctrl;
                case 0xC04: return fdcbt;
                default: return 0u;
            }
        }

        public void WriteDoubleWord(long offset, uint value)
        {
            if (offset >= MbBaseOffset && offset < MbBaseOffset + (MaxMessageBuffers * 16))
            {
                int rel = (int)(offset - MbBaseOffset);
                int wordIdx = rel / 4;
                int mbIdx = rel / 16;
                mbRam[wordIdx] = value;

                if ((rel % 16) == 0 && IsNormalMode())
                {
                    uint code = (value >> 24) & 0xFu;
                    if (code == MbCodeTxData)
                    {
                        if (TxHold)
                        {
                            if (!pendingTx.Contains(mbIdx))
                            {
                                pendingTx.Enqueue(mbIdx);
                            }
                        }
                        else
                        {
                            CompleteTransmitMailbox(mbIdx);
                        }
                    }
                }
                return;
            }

            if (offset >= RximrBaseOffset && offset < RximrBaseOffset + (MaxMessageBuffers * 4))
            {
                int idx = (int)((offset - RximrBaseOffset) / 4);
                rximr[idx] = value;
                return;
            }

            switch (offset)
            {
                case 0x000:
                    WriteMcr(value);
                    break;
                case 0x004:
                    ctrl1 = value;
                    break;
                case 0x008:
                    timerCounter = value & 0xFFFFu;
                    break;
                case 0x010:
                    rxmgmask = value;
                    break;
                case 0x014:
                    rx14mask = value;
                    break;
                case 0x018:
                    rx15mask = value;
                    break;
                case 0x028:
                    imask1 = value;
                    UpdateInterrupt();
                    break;
                case 0x030:
                    iflag1 &= ~value;
                    UpdateInterrupt();
                    break;
                case 0x034:
                    ctrl2 = value;
                    break;
                case 0x050:
                    cbt = value;
                    break;
                case 0xC00:
                    fdctrl = value;
                    break;
                case 0xC04:
                    fdcbt = value;
                    break;
                default:
                    break;
            }
        }

        public void OnFrameReceived(CANMessageFrame message)
        {
            if (message == null || !IsNormalMode())
            {
                return;
            }

            int maxMb = Math.Min((int)(mcr & 0x7Fu) + 1, MaxMessageBuffers);
            bool irmq = (mcr & McrIrmq) != 0;
            bool eacen = (ctrl2 & Ctrl2Eacen) != 0;

            uint incomingIdWord = message.ExtendedFormat
                ? (message.Id & 0x1FFFFFFFu)
                : ((message.Id & 0x7FFu) << 18);

            // Pass 1: Deliver non-RTR remote Data responses into RTR-switched TX MBs (8..maxMb-1)
            // honoring each mailbox's RXIMR acceptance mask, reproducing real FlexCAN RTR ownership.
            if (!message.RemoteFrame)
            {
                for (int i = 8; i < maxMb; i++)
                {
                    int baseIdx = i * 4;
                    uint cs = mbRam[baseIdx];
                    uint code = (cs >> 24) & 0xFu;
                    if (code != MbCodeRxEmpty)
                    {
                        continue;
                    }
                    bool mbIde = (cs & MbCsIde) != 0;
                    uint filterId = mbRam[baseIdx + 1] & 0x1FFFFFFFu;
                    uint mask = irmq
                        ? rximr[i]
                        : (i == 14 ? rx14mask : (i == 15 ? rx15mask : rxmgmask));
                    uint idMask = mask & 0x1FFFFFFFu;
                    if (mbIde == message.ExtendedFormat && ((incomingIdWord ^ filterId) & idMask) == 0)
                    {
                        StoreReceivedFrame(i, message, incomingIdWord);
                        this.Log(LogLevel.Info, "CAN_FLEX> RTR_RX_MB{0} id=0x{1:X} len={2}",
                            i, message.Id, message.Data?.Length ?? 0);
                        return;
                    }
                }
            }

            // Pass 2: Standard RX mailbox matching across 0..maxMb-1
            for (int i = 0; i < maxMb; i++)
            {
                int baseIdx = i * 4;
                uint cs = mbRam[baseIdx];
                uint code = (cs >> 24) & 0xFu;
                if (code != MbCodeRxEmpty)
                {
                    continue;
                }

                uint mask = irmq
                    ? rximr[i]
                    : (i == 14 ? rx14mask : (i == 15 ? rx15mask : rxmgmask));

                bool mbIde = (cs & MbCsIde) != 0;
                if (!eacen)
                {
                    if (mbIde != message.ExtendedFormat)
                    {
                        continue;
                    }
                }
                else
                {
                    if ((mask & (1u << 30)) != 0 && mbIde != message.ExtendedFormat)
                    {
                        continue;
                    }
                    bool mbRtr = (cs & MbCsRtr) != 0;
                    if ((mask & (1u << 31)) != 0 && mbRtr != message.RemoteFrame)
                    {
                        continue;
                    }
                }

                uint filterId = mbRam[baseIdx + 1] & 0x1FFFFFFFu;
                uint idMask = mask & 0x1FFFFFFFu;
                if (((incomingIdWord ^ filterId) & idMask) != 0)
                {
                    continue;
                }

                StoreReceivedFrame(i, message, incomingIdWord);
                return;
            }
        }

        private void StoreReceivedFrame(int mbIdx, CANMessageFrame message, uint incomingIdWord)
        {
            int baseIdx = mbIdx * 4;
            int dlc = Math.Min(message.Data?.Length ?? 0, 8);
            uint newCs = (MbCodeRxFull << 24) |
                         ((uint)dlc << 16) |
                         ((++timerCounter) & 0xFFFFu);
            if (message.ExtendedFormat)
            {
                newCs |= MbCsIde | MbCsSrr;
            }
            if (message.RemoteFrame)
            {
                newCs |= MbCsRtr;
            }

            uint w0 = 0;
            uint w1 = 0;
            if (message.Data != null)
            {
                for (int b = 0; b < dlc; b++)
                {
                    if (b < 4)
                    {
                        w0 |= (uint)message.Data[b] << (24 - (b * 8));
                    }
                    else
                    {
                        w1 |= (uint)message.Data[b] << (24 - ((b - 4) * 8));
                    }
                }
            }

            mbRam[baseIdx + 0] = newCs;
            mbRam[baseIdx + 1] = incomingIdWord;
            mbRam[baseIdx + 2] = w0;
            mbRam[baseIdx + 3] = w1;

            SetIflag(mbIdx);
        }

        private void WriteMcr(uint value)
        {
            if ((value & McrSoftRst) != 0)
            {
                ctrl1 = 0;
                ctrl2 = 0;
                rxmgmask = 0xFFFFFFFFu;
                rx14mask = 0xFFFFFFFFu;
                rx15mask = 0xFFFFFFFFu;
                imask1 = 0;
                iflag1 = 0;
                pendingTx.Clear();
                mcr = McrFrz | McrHalt | McrFrzAck | McrNotRdy | McrSupv | 0x0Fu;
                UpdateInterrupt();
                return;
            }

            uint next = value & ~(McrSoftRst | McrLpmAck | McrFrzAck | McrNotRdy);
            bool mdis = (next & McrMdis) != 0;
            bool freeze = (next & McrFrz) != 0 && (next & McrHalt) != 0;

            if (mdis)
            {
                next |= McrLpmAck | McrNotRdy;
            }
            if (freeze && !FailFreezeAck)
            {
                next |= McrFrzAck | McrNotRdy;
                pendingTx.Clear();
            }
            if (!freeze && FailFreezeExit)
            {
                next |= McrFrzAck | McrNotRdy;
            }

            mcr = next;
        }

        private bool IsNormalMode()
        {
            return (mcr & (McrMdis | McrFrzAck)) == 0;
        }

        private void CompleteTransmitMailbox(int mbIdx)
        {
            int baseIdx = mbIdx * 4;
            uint cs = mbRam[baseIdx + 0];
            uint idWord = mbRam[baseIdx + 1];
            uint w0 = mbRam[baseIdx + 2];
            uint w1 = mbRam[baseIdx + 3];

            int dlc = (int)Math.Min((cs >> 16) & 0xFu, 8u);
            bool rtr = (cs & MbCsRtr) != 0;
            bool ide = (cs & MbCsIde) != 0;
            uint id = ide ? (idWord & 0x1FFFFFFFu) : ((idWord >> 18) & 0x7FFu);

            var data = new byte[dlc];
            if (!rtr)
            {
                for (int b = 0; b < dlc; b++)
                {
                    data[b] = b < 4
                        ? (byte)((w0 >> (24 - (b * 8))) & 0xFFu)
                        : (byte)((w1 >> (24 - ((b - 4) * 8))) & 0xFFu);
                }
            }

            // Per NXP FlexCAN RM: transmitting a Remote Frame (RTR=1) switches the
            // TX mailbox into RX_EMPTY (0x4) with matching ID/IDE (and RTR=0) to
            // capture the remote Data response; normal Data TX transitions to TX_INACTIVE (0x8).
            uint nextCode = rtr ? MbCodeRxEmpty : MbCodeTxInactive;
            uint nextCs = (cs & ~(0xFu << 24) & ~0xFFFFu & ~MbCsRtr) |
                          (nextCode << 24) |
                          ((++timerCounter) & 0xFFFFu);
            mbRam[baseIdx + 0] = nextCs;
            SetIflag(mbIdx);

            var frame = new CANMessageFrame(id, data, ide, rtr, false, false);
            bool loopback = (ctrl1 & Ctrl1Lpb) != 0;
            bool srxdis = (mcr & McrSrxDis) != 0;

            if (loopback)
            {
                OnFrameReceived(frame);
            }
            else
            {
                FrameSent?.Invoke(frame);
                if (!srxdis)
                {
                    OnFrameReceived(frame);
                }
            }
        }

        private void SetIflag(int mbIdx)
        {
            if (mbIdx >= 0 && mbIdx < 32)
            {
                iflag1 |= (1u << mbIdx);
            }
            UpdateInterrupt();
        }

        private void UpdateInterrupt()
        {
            IRQ.Set((iflag1 & imask1) != 0);
        }

        private const int MaxMessageBuffers = 32;
        private const int MbBaseOffset = 0x080;
        private const int RximrBaseOffset = 0x880;

        private const uint McrIrmq    = 1u << 16;
        private const uint McrSrxDis  = 1u << 17;
        private const uint McrLpmAck  = 1u << 20;
        private const uint McrSupv    = 1u << 23;
        private const uint McrFrzAck  = 1u << 24;
        private const uint McrSoftRst = 1u << 25;
        private const uint McrNotRdy  = 1u << 27;
        private const uint McrHalt    = 1u << 28;
        private const uint McrFrz     = 1u << 30;
        private const uint McrMdis    = 1u << 31;

        private const uint Ctrl1Lpb   = 1u << 12;
        private const uint Ctrl2Eacen = 1u << 16;

        private const uint MbCsRtr    = 1u << 20;
        private const uint MbCsIde    = 1u << 21;
        private const uint MbCsSrr    = 1u << 22;

        private const uint MbCodeRxFull     = 0x2u;
        private const uint MbCodeRxEmpty    = 0x4u;
        private const uint MbCodeTxInactive = 0x8u;
        private const uint MbCodeTxData     = 0xCu;

        private readonly uint[] mbRam;
        private readonly uint[] rximr;
        private readonly Queue<int> pendingTx;
        private uint mcr;
        private uint ctrl1;
        private uint ctrl2;
        private uint rxmgmask;
        private uint rx14mask;
        private uint rx15mask;
        private uint imask1;
        private uint iflag1;
        private uint cbt;
        private uint fdctrl;
        private uint fdcbt;
        private uint timerCounter;
    }
}
