using System;
using Antmicro.Renode.Core;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.Bus;
using Antmicro.Renode.Peripherals.UART;

namespace Antmicro.Renode.Peripherals.UART
{
    // External virtual UART echo peer for Renode testing (e.g. LPUART0 /dev/ttyS1).
    // Echoes every transmitted byte back to the UART RX without internal loopback.
    public class UARTEchoPeer : IDoubleWordPeripheral
    {
        public UARTEchoPeer(IUART uart)
        {
            this.uart = uart;
            this.uart.CharReceived += OnCharReceived;
        }

        public int EchoedBytes { get; private set; }

        private void OnCharReceived(byte ch)
        {
            EchoedBytes++;
            uart.WriteChar(ch);
        }

        public uint ReadDoubleWord(long offset) => 0u;
        public void WriteDoubleWord(long offset, uint value) { }
        public void Reset() { EchoedBytes = 0; }

        private readonly IUART uart;
    }
}
