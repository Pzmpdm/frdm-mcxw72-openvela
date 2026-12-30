using System;
using Antmicro.Renode.Core;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.I2C;

namespace Antmicro.Renode.Peripherals.Sensors
{
    // NXP FXLS8964AF 12-bit 3-axis accelerometer (U10 on FRDM-MCXW72, LPI2C1 @ 0x19).
    // Default acceleration: (0, 0, +1024) LSB => +1.0g on Z-axis at +/-2g FSR (0.98 mg/LSB).
    // Monitor helpers:
    //   sysbus.lpi2c1.fxls8964af SetAccelerationRaw 100 -50 1024
    //   sysbus.lpi2c1.fxls8964af SetTemperatureC 28
    public class FXLS8964AF : II2CPeripheral
    {
        public FXLS8964AF()
        {
            INT1 = new GPIO();
            INT2 = new GPIO();
            registers = new byte[64];
            Reset();
        }

        public GPIO INT1 { get; }
        public GPIO INT2 { get; }

        public short AccelX { get; set; }
        public short AccelY { get; set; }
        public short AccelZ { get; set; }
        public sbyte TemperatureOffsetC { get; set; }

        public void SetAccelerationRaw(int x, int y, int z)
        {
            AccelX = (short)Math.Max(-2048, Math.Min(2047, x));
            AccelY = (short)Math.Max(-2048, Math.Min(2047, y));
            AccelZ = (short)Math.Max(-2048, Math.Min(2047, z));
            dataReady = true;
            UpdateInterruptPins();
            this.Log(LogLevel.Info, "FXLS8964AF acceleration set to raw ({0}, {1}, {2})", AccelX, AccelY, AccelZ);
        }

        public void SetTemperatureC(int celsius)
        {
            int delta = Math.Max(-128, Math.Min(127, celsius - 25));
            TemperatureOffsetC = (sbyte)delta;
        }

        public void Reset()
        {
            Array.Clear(registers, 0, registers.Length);
            registers[RegWhoAmI] = WhoAmIValue;
            registers[RegProdRev] = 0x10;
            AccelX = 0;
            AccelY = 0;
            AccelZ = 1024; // +1g at +/-2g FSR
            TemperatureOffsetC = 0; // 25 C
            regAddr = 0;
            dataReady = true;
            INT1.Unset();
            INT2.Unset();
        }

        public void Write(byte[] data)
        {
            if (data == null || data.Length == 0)
            {
                return;
            }
            regAddr = data[0];
            for (int i = 1; i < data.Length; i++)
            {
                WriteRegister(regAddr, data[i]);
                regAddr = (byte)((regAddr + 1) & 0x3F);
            }
        }

        public byte[] Read(int count)
        {
            var result = new byte[count];
            for (int i = 0; i < count; i++)
            {
                result[i] = ReadRegister(regAddr);
                regAddr = (byte)((regAddr + 1) & 0x3F);
            }
            return result;
        }

        public void FinishTransmission()
        {
        }

        private byte ReadRegister(byte addr)
        {
            switch (addr)
            {
                case RegIntStatus:
                    return (byte)((IsActive && dataReady) ? 0x80 : 0x00);
                case RegTempOut:
                    return (byte)TemperatureOffsetC;
                case RegOutXLsb:
                    return (byte)(AccelX & 0xFF);
                case RegOutXMsb:
                    return (byte)((AccelX >> 8) & 0xFF);
                case RegOutYLsb:
                    return (byte)(AccelY & 0xFF);
                case RegOutYMsb:
                    return (byte)((AccelY >> 8) & 0xFF);
                case RegOutZLsb:
                    return (byte)(AccelZ & 0xFF);
                case RegOutZMsb:
                    return (byte)((AccelZ >> 8) & 0xFF);
                case RegWhoAmI:
                    return WhoAmIValue;
                case RegSysMode:
                    return (byte)(IsActive ? 0x01 : 0x00);
                default:
                    return addr < registers.Length ? registers[addr] : (byte)0;
            }
        }

        private void WriteRegister(byte addr, byte value)
        {
            if (addr == RegSensConfig1 && (value & 0x80) != 0)
            {
                Reset();
                return;
            }
            if (addr < registers.Length && addr != RegWhoAmI && addr != RegProdRev)
            {
                registers[addr] = value;
                if (addr == RegSensConfig1 || addr == RegIntEn || addr == RegIntPinSel)
                {
                    UpdateInterruptPins();
                }
            }
        }

        private bool IsActive => (registers[RegSensConfig1] & 0x01) != 0;

        private void UpdateInterruptPins()
        {
            bool drdyEn = (registers[RegIntEn] & 0x80) != 0;
            bool active = IsActive && dataReady && drdyEn;
            bool routeToInt1 = (registers[RegIntPinSel] & 0x80) == 0;
            INT1.Set(active && routeToInt1);
            INT2.Set(active && !routeToInt1);
        }

        private readonly byte[] registers;
        private byte regAddr;
        private bool dataReady;

        private const byte WhoAmIValue    = 0x84; // FXLS8964AF
        private const byte RegIntStatus   = 0x00;
        private const byte RegTempOut     = 0x01;
        private const byte RegOutXLsb     = 0x04;
        private const byte RegOutXMsb     = 0x05;
        private const byte RegOutYLsb     = 0x06;
        private const byte RegOutYMsb     = 0x07;
        private const byte RegOutZLsb     = 0x08;
        private const byte RegOutZMsb     = 0x09;
        private const byte RegProdRev     = 0x12;
        private const byte RegWhoAmI      = 0x13;
        private const byte RegSysMode     = 0x14;
        private const byte RegSensConfig1 = 0x15;
        private const byte RegIntEn       = 0x20;
        private const byte RegIntPinSel   = 0x21;
    }
}
