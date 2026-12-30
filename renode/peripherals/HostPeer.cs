using System;
using System.Text;
using Antmicro.Renode.Core;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.Bus;
using Antmicro.Renode.Peripherals.UART;

namespace Antmicro.Renode.Peripherals.UART
{
    // Virtual MCU-Link (U8 LPC55S69) USB-to-UART VCOM bridge peer for FRDM-MCXW72 LPUART1.
    //  * Logs firmware UART output line-by-line (plus raw hex on Noisy)
    //  * Inject "CMD" sends "CMD\r\n" into LPUART1 RX
    //  * AutoScript true replays verification commands at 50ms virtual time intervals
    public class HostPeer : IDoubleWordPeripheral
    {
        public HostPeer(IMachine machine, IUART uart)
        {
            this.uart = uart;
            this.lineBuffer = new StringBuilder();
            uart.CharReceived += OnCharReceived;
            machine.ObtainManagedThread(AutoTick, 50, "MCU-Link VCOM auto script", this).Start();
            Reset();
        }

        public bool AutoScript { get; set; }

        public void Inject(string text)
        {
            Send(text + "\r\n");
        }

        public void InjectRaw(string text)
        {
            Send(text);
        }

        public void Reset()
        {
            scriptIndex = 0;
            AutoScript = false;
            lineBuffer.Clear();
        }

        public uint ReadDoubleWord(long offset) => 0;

        public void WriteDoubleWord(long offset, uint value)
        {
        }

        private void OnCharReceived(byte value)
        {
            if (value == '\r')
            {
                return;
            }
            if (value == '\n')
            {
                this.Log(LogLevel.Info, "VCOM> {0}", lineBuffer.ToString());
                lineBuffer.Clear();
            }
            else if (value >= 0x20 && value <= 0x7E)
            {
                lineBuffer.Append((char)value);
            }
            else
            {
                lineBuffer.AppendFormat("\\x{0:X2}", value);
            }
        }

        private void Send(string text)
        {
            this.Log(LogLevel.Info, "VCOM< {0}", text.TrimEnd());
            foreach (var ch in text)
            {
                uart.WriteChar((byte)ch);
            }
        }

        private void AutoTick()
        {
            if (!AutoScript)
            {
                return;
            }
            if (scriptIndex < script.Length)
            {
                Inject(script[scriptIndex++]);
            }
            else
            {
                AutoScript = false;
                this.Log(LogLevel.Info, "VCOM SCRIPT DONE");
            }
        }

        private readonly IUART uart;
        private readonly StringBuilder lineBuffer;
        private int scriptIndex;

        private static readonly string[] script =
        {
            "PING",
            "ACCEL",
            "FLASH",
            "LED RGB",
            "BTN",
        };
    }
}
