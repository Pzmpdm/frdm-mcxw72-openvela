using System;
using System.Text;
using Antmicro.Renode.Core;
using Antmicro.Renode.Core.CAN;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.Bus;
using Antmicro.Renode.Peripherals.CAN;

namespace Antmicro.Renode.Peripherals.CAN
{
    // Lightweight virtual CAN bus peer for Renode CANHub end-to-end testing.
    // Logs every received CAN frame and echoes it back with (id + 1) so the
    // target firmware verifies both real TX and RX paths without internal loopback.
    public class CANEchoPeer : ICAN, IDoubleWordPeripheral
    {
        public event Action<CANMessageFrame> FrameSent;

        public uint ReadDoubleWord(long offset) => 0;

        public void WriteDoubleWord(long offset, uint value)
        {
        }

        public void OnFrameReceived(CANMessageFrame message)
        {
            if (message == null)
            {
                return;
            }

            var sb = new StringBuilder();
            if (message.Data != null)
            {
                foreach (var b in message.Data)
                {
                    sb.AppendFormat("{0:X2}", b);
                }
            }

            this.Log(LogLevel.Info, "CAN_PEER> RX id=0x{0:X} ext={1} len={2} data={3}",
                message.Id, message.ExtendedFormat, message.Data?.Length ?? 0, sb.ToString());

            uint replyId = message.ExtendedFormat
                ? ((message.Id + 1u) & 0x1FFFFFFFu)
                : ((message.Id + 1u) & 0x7FFu);

            var reply = new CANMessageFrame(
                replyId,
                message.Data ?? Array.Empty<byte>(),
                message.ExtendedFormat,
                message.RemoteFrame,
                message.FDFormat,
                message.BitRateSwitch);

            FrameSent?.Invoke(reply);
        }

        public void Reset()
        {
        }
    }
}
