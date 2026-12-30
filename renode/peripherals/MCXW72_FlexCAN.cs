using System;
using System.Collections.Generic;
using Antmicro.Renode.Core;
using Antmicro.Renode.Core.CAN;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.Bus;

namespace Antmicro.Renode.Peripherals.CAN
{
    // Hardware-accurate NXP MCXW727C FlexCAN0 peripheral model for Renode.
    // Implements MCR/CTRL1/CTRL2/CBT/FDCTRL/FDCBT/TIMER/RXMGMASK/RX14MASK/RX15MASK/
    // IMASK1/IFLAG1, 512-byte MB RAM (0x080..0x27F) supporting both Classic CAN
    // (32 x 16B MBs) and ISO CAN-FD (MBDSR0=0..3 -> 16/24/40/72B MBs; 7 x 72B MBs
    // at MBDSR0=3 matching PERI_CAN.h), and individual RXIMR0..31 (0x880..0x8FF).
    public class MCXW72_FlexCAN : ICAN, IDoubleWordPeripheral, IKnownSize
    {
        public MCXW72_FlexCAN()
        {
            IRQ = new GPIO();
            mbRam = new uint[MbRamWords];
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

        private bool IsCanFdEnabled => (mcr & McrFden) != 0;

        private int MbStrideWords
        {
            get
            {
                if (!IsCanFdEnabled)
                {
                    return 4; // 16 bytes
                }
                uint mbdsr0 = (fdctrl >> 16) & 0x3u;
                switch (mbdsr0)
                {
                    case 0: return 4;   // 8B payload  -> 16B MB
                    case 1: return 6;   // 16B payload -> 24B MB
                    case 2: return 10;  // 32B payload -> 40B MB
                    default: return 18; // 64B payload -> 72B MB (max 7 MBs in 512B RAM)
                }
            }
        }

        private int MbStrideBytes => MbStrideWords * 4;
        private int MaxMbForGeometry => MbRamBytes / MbStrideBytes;
        private int FirstTxMb => IsCanFdEnabled ? 4 : 8;

        public void FlushPendingTx()
        {
            TxHold = false;
            int stride = MbStrideWords;
            while (pendingTx.Count > 0)
            {
                int mbIdx = pendingTx.Dequeue();
                int baseIdx = mbIdx * stride;
                if (baseIdx < MbRamWords)
                {
                    uint code = (mbRam[baseIdx] >> 24) & 0xFu;
                    if (IsNormalMode() && code == MbCodeTxData)
                    {
                        CompleteTransmitMailbox(mbIdx);
                    }
                }
            }
        }

        public int PendingTxCount => pendingTx.Count;
        public int IllegalFdRtrDropCount { get; private set; }

        public int ActiveRtrMailboxCount
        {
            get
            {
                int count = 0;
                int stride = MbStrideWords;
                int maxMb = Math.Min((int)(mcr & 0x7Fu) + 1, MaxMbForGeometry);
                for (int i = FirstTxMb; i < maxMb; i++)
                {
                    uint code = (mbRam[i * stride] >> 24) & 0xFu;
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
            IllegalFdRtrDropCount = 0;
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
            if (offset >= MbBaseOffset && offset < MbBaseOffset + MbRamBytes)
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
            if (offset >= MbBaseOffset && offset < MbBaseOffset + MbRamBytes)
            {
                int rel = (int)(offset - MbBaseOffset);
                int wordIdx = rel / 4;
                int strideBytes = MbStrideBytes;
                int mbIdx = rel / strideBytes;
                mbRam[wordIdx] = value;

                if ((rel % strideBytes) == 0 && mbIdx < MaxMbForGeometry && IsNormalMode())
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

            if (message.FDFormat && !IsCanFdEnabled)
            {
                return;
            }

            int stride = MbStrideWords;
            int maxMb = Math.Min((int)(mcr & 0x7Fu) + 1, MaxMbForGeometry);
            bool irmq = (mcr & McrIrmq) != 0;
            bool eacen = (ctrl2 & Ctrl2Eacen) != 0;

            uint incomingIdWord = message.ExtendedFormat
                ? (message.Id & 0x1FFFFFFFu)
                : ((message.Id & 0x7FFu) << 18);

            // Pass 1: Deliver non-RTR Classic Data responses into RTR-switched TX MBs
            if (!message.RemoteFrame && !message.FDFormat)
            {
                for (int i = FirstTxMb; i < maxMb; i++)
                {
                    int baseIdx = i * stride;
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
                int baseIdx = i * stride;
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

        private static uint LengthToDlc(int len, bool fd)
        {
            if (len <= 8) return (uint)Math.Max(len, 0);
            if (!fd) return 8u;
            if (len <= 12) return 9u;
            if (len <= 16) return 10u;
            if (len <= 20) return 11u;
            if (len <= 24) return 12u;
            if (len <= 32) return 13u;
            if (len <= 48) return 14u;
            return 15u;
        }

        private static int DlcToLength(uint dlc, bool fd)
        {
            int idx = (int)(dlc & 0xFu);
            if (!fd) return Math.Min(idx, 8);
            return DlcTable[idx];
        }

        private void StoreReceivedFrame(int mbIdx, CANMessageFrame message, uint incomingIdWord)
        {
            int stride = MbStrideWords;
            int baseIdx = mbIdx * stride;
            int maxDataBytes = (stride - 2) * 4;
            int rawLen = message.Data?.Length ?? 0;
            int copyLen = Math.Min(rawLen, maxDataBytes);
            uint dlc = LengthToDlc(copyLen, message.FDFormat);

            uint newCs = (MbCodeRxFull << 24) |
                         ((dlc & 0xFu) << 16) |
                         ((++timerCounter) & 0xFFFFu);
            if (message.FDFormat)
            {
                newCs |= MbCsEdl;
                if (message.BitRateSwitch && ((fdctrl & FdCtrlFdRate) != 0))
                {
                    newCs |= MbCsBrs;
                }
            }
            if (message.ExtendedFormat)
            {
                newCs |= MbCsIde | MbCsSrr;
            }
            if (message.RemoteFrame && !message.FDFormat)
            {
                newCs |= MbCsRtr;
            }

            int dataWords = stride - 2;
            for (int w = 0; w < dataWords; w++)
            {
                uint word = 0u;
                if (message.Data != null)
                {
                    for (int b = 0; b < 4; b++)
                    {
                        int off = w * 4 + b;
                        if (off < copyLen)
                        {
                            word |= (uint)message.Data[off] << (24 - b * 8);
                        }
                    }
                }
                mbRam[baseIdx + 2 + w] = word;
            }

            mbRam[baseIdx + 0] = newCs;
            mbRam[baseIdx + 1] = incomingIdWord;

            SetIflag(mbIdx);
        }

        private void WriteMcr(uint value)
        {
            if ((value & McrSoftRst) != 0)
            {
                ctrl1 = 0;
                ctrl2 = 0;
                cbt = 0;
                fdctrl = 0;
                fdcbt = 0;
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
            int stride = MbStrideWords;
            int baseIdx = mbIdx * stride;
            uint cs = mbRam[baseIdx + 0];
            uint idWord = mbRam[baseIdx + 1];

            bool edl = IsCanFdEnabled && ((cs & MbCsEdl) != 0);
            bool brs = edl && ((cs & MbCsBrs) != 0) && ((fdctrl & FdCtrlFdRate) != 0);
            bool rtr = (cs & MbCsRtr) != 0;
            bool ide = (cs & MbCsIde) != 0;

            if (edl && rtr)
            {
                IllegalFdRtrDropCount++;
                this.Log(LogLevel.Warning, "CAN_FLEX> Dropped illegal FD-RTR TX in MB{0}", mbIdx);
                mbRam[baseIdx + 0] = (cs & ~(0xFu << 24)) | (MbCodeTxInactive << 24);
                return;
            }

            uint dlc = (cs >> 16) & 0xFu;
            int len = DlcToLength(dlc, edl);
            int maxDataBytes = (stride - 2) * 4;
            if (len > maxDataBytes)
            {
                len = maxDataBytes;
            }

            uint id = ide ? (idWord & 0x1FFFFFFFu) : ((idWord >> 18) & 0x7FFu);
            var data = new byte[len];
            if (!rtr)
            {
                for (int b = 0; b < len; b++)
                {
                    uint word = mbRam[baseIdx + 2 + (b / 4)];
                    data[b] = (byte)((word >> (24 - ((b % 4) * 8))) & 0xFFu);
                }
            }

            uint nextCode = (!edl && rtr) ? MbCodeRxEmpty : MbCodeTxInactive;
            uint nextCs = (cs & ~(0xFu << 24) & ~0xFFFFu & ~MbCsRtr) |
                          (nextCode << 24) |
                          ((++timerCounter) & 0xFFFFu);
            mbRam[baseIdx + 0] = nextCs;
            SetIflag(mbIdx);

            var frame = new CANMessageFrame(id, data, ide, rtr, edl, brs);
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
        private const int MbRamBytes = 512;
        private const int MbRamWords = MbRamBytes / 4;
        private const int MbBaseOffset = 0x080;
        private const int RximrBaseOffset = 0x880;

        private const uint McrFden    = 1u << 11;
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

        private const uint Ctrl1Lpb     = 1u << 12;
        private const uint Ctrl2Eacen   = 1u << 16;
        private const uint FdCtrlFdRate = 1u << 31;

        private const uint MbCsRtr    = 1u << 20;
        private const uint MbCsIde    = 1u << 21;
        private const uint MbCsSrr    = 1u << 22;
        private const uint MbCsBrs    = 1u << 30;
        private const uint MbCsEdl    = 1u << 31;

        private const uint MbCodeRxFull     = 0x2u;
        private const uint MbCodeRxEmpty    = 0x4u;
        private const uint MbCodeTxInactive = 0x8u;
        private const uint MbCodeTxData     = 0xCu;

        private static readonly int[] DlcTable =
        {
            0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64
        };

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
