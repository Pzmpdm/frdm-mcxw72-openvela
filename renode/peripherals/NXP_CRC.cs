using System;
using Antmicro.Renode.Core;
using Antmicro.Renode.Peripherals.Bus;

namespace Antmicro.Renode.Peripherals.Miscellaneous
{
    // Hardware-accurate NXP MCXW727C CRC0 engine (PERI_CRC.h / fsl_crc.c).
    // Supports 8-bit DATALL and 32-bit DATA accesses, GPOLY, and CTRL
    // (TCRC 16/32-bit, WAS seed load, FXOR complement read, TOT write transpose,
    // TOTR read transpose including 16-bit upper-half shift when TOTR >= 2).
    public class NXP_CRC : IDoubleWordPeripheral, IBytePeripheral, IKnownSize
    {
        public NXP_CRC()
        {
            Reset();
        }

        public long Size => 0x1000;

        public void Reset()
        {
            data = 0xFFFFFFFFu;
            gpoly = 0x00001021u;
            ctrl = 0u;
        }

        private static byte BitReverse8(byte b)
        {
            uint v = b;
            v = ((v & 0x55u) << 1) | ((v & 0xAAu) >> 1);
            v = ((v & 0x33u) << 2) | ((v & 0xCCu) >> 2);
            v = ((v & 0x0Fu) << 4) | ((v & 0xF0u) >> 4);
            return (byte)v;
        }

        private static uint SwapBytes32(uint v)
        {
            return ((v & 0x000000FFu) << 24) |
                   ((v & 0x0000FF00u) << 8)  |
                   ((v & 0x00FF0000u) >> 8)  |
                   ((v & 0xFF000000u) >> 24);
        }

        private static uint Transpose32(uint v, uint mode)
        {
            switch (mode & 3u)
            {
                case 1u:
                    return ((uint)BitReverse8((byte)(v >> 24)) << 24) |
                           ((uint)BitReverse8((byte)(v >> 16)) << 16) |
                           ((uint)BitReverse8((byte)(v >> 8))  << 8)  |
                           ((uint)BitReverse8((byte)(v)));
                case 2u:
                    return SwapBytes32(Transpose32(v, 1u));
                case 3u:
                    return SwapBytes32(v);
                default:
                    return v;
            }
        }

        private void FeedByte(byte raw)
        {
            uint tot = (ctrl >> 30) & 3u;
            bool is32 = (ctrl & (1u << 24)) != 0u;
            byte b = (tot == 1u || tot == 2u) ? BitReverse8(raw) : raw;

            if (is32)
            {
                data ^= ((uint)b << 24);
                for (int i = 0; i < 8; i++)
                {
                    if ((data & 0x80000000u) != 0u)
                    {
                        data = (data << 1) ^ gpoly;
                    }
                    else
                    {
                        data <<= 1;
                    }
                }
            }
            else
            {
                uint crc16 = data & 0xFFFFu;
                uint poly16 = gpoly & 0xFFFFu;
                crc16 ^= ((uint)b << 8);
                for (int i = 0; i < 8; i++)
                {
                    if ((crc16 & 0x8000u) != 0u)
                    {
                        crc16 = ((crc16 << 1) ^ poly16) & 0xFFFFu;
                    }
                    else
                    {
                        crc16 = (crc16 << 1) & 0xFFFFu;
                    }
                }
                data = crc16;
            }
        }

        private uint ReadResult32()
        {
            bool fxor = (ctrl & (1u << 26)) != 0u;
            uint totr = (ctrl >> 28) & 3u;
            bool is32 = (ctrl & (1u << 24)) != 0u;

            uint v = is32 ? data : (data & 0xFFFFu);
            v = Transpose32(v, totr);
            if (fxor)
            {
                if (is32)
                {
                    v ^= 0xFFFFFFFFu;
                }
                else
                {
                    v ^= (totr >= 2u) ? 0xFFFF0000u : 0x0000FFFFu;
                }
            }
            return v;
        }

        public uint ReadDoubleWord(long offset)
        {
            switch (offset)
            {
                case 0x00: return ReadResult32();
                case 0x04: return gpoly;
                case 0x08: return ctrl;
                default:   return 0u;
            }
        }

        public void WriteDoubleWord(long offset, uint value)
        {
            switch (offset)
            {
                case 0x00:
                    if ((ctrl & (1u << 25)) != 0u) // WAS=1: load seed
                    {
                        bool is32 = (ctrl & (1u << 24)) != 0u;
                        data = is32 ? value : (value & 0xFFFFu);
                    }
                    else
                    {
                        uint tot = (ctrl >> 30) & 3u;
                        uint v = (tot == 2u || tot == 3u) ? SwapBytes32(value) : value;
                        FeedByte((byte)((v >> 24) & 0xFFu));
                        FeedByte((byte)((v >> 16) & 0xFFu));
                        FeedByte((byte)((v >> 8)  & 0xFFu));
                        FeedByte((byte)(v & 0xFFu));
                    }
                    break;
                case 0x04:
                    gpoly = value;
                    break;
                case 0x08:
                    ctrl = value;
                    break;
                default:
                    break;
            }
        }

        public byte ReadByte(long offset)
        {
            uint word = ReadDoubleWord(offset & ~3L);
            int shift = (int)((offset & 3L) * 8);
            return (byte)((word >> shift) & 0xFFu);
        }

        public void WriteByte(long offset, byte value)
        {
            if (offset == 0x00) // DATALL
            {
                if ((ctrl & (1u << 25)) != 0u)
                {
                    data = (data & ~0xFFu) | value;
                }
                else
                {
                    FeedByte(value);
                }
            }
            else if (offset == 0x0B) // CTRLHU
            {
                ctrl = (ctrl & 0x00FFFFFFu) | ((uint)value << 24);
            }
        }

        private uint data;
        private uint gpoly;
        private uint ctrl;
    }
}
