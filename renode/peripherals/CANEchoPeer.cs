using System;
using System.Collections.Generic;
using System.Text;
using Antmicro.Renode.Core;
using Antmicro.Renode.Core.CAN;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.Bus;
using Antmicro.Renode.Peripherals.CAN;

namespace Antmicro.Renode.Peripherals.CAN
{
    // Virtual CAN bus peer for Renode CANHub end-to-end testing:
    //  - Data frames: logs receipt and echoes back with (id + 1) and same payload.
    //  - RTR frames : logs receipt and replies with a SAME-ID Data frame (AA BB CC DD ...),
    //                 optionally deferred via HoldRtrReply / FlushRtrReplies() so the test
    //                 can verify concurrent ordinary TX while an RTR TX->RX MB is pending.
    public class CANEchoPeer : ICAN, IDoubleWordPeripheral
    {
        public event Action<CANMessageFrame> FrameSent;

        public bool HoldRtrReply { get; set; }

        public void FlushRtrReplies()
        {
            HoldRtrReply = false;
            while (deferredRtrReplies.Count > 0)
            {
                var reply = deferredRtrReplies.Dequeue();
                FrameSent?.Invoke(reply);
            }
        }

        public void ClearRtrReplies()
        {
            HoldRtrReply = false;
            deferredRtrReplies.Clear();
        }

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

            this.Log(LogLevel.Info, "CAN_PEER> RX id=0x{0:X} ext={1} rtr={2} len={3} data={4} fd={5} brs={6}",
                message.Id, message.ExtendedFormat, message.RemoteFrame,
                message.Data?.Length ?? 0, sb.ToString(),
                message.FDFormat, message.BitRateSwitch);

            if (message.RemoteFrame)
            {
                int len = Math.Min(message.Data?.Length ?? 0, 8);
                var payload = new byte[len];
                for (int i = 0; i < len; i++)
                {
                    payload[i] = RtrResponsePattern[i];
                }

                var dataReply = new CANMessageFrame(
                    message.Id,
                    payload,
                    message.ExtendedFormat,
                    false,
                    false,
                    false);

                if (HoldRtrReply)
                {
                    deferredRtrReplies.Enqueue(dataReply);
                }
                else
                {
                    FrameSent?.Invoke(dataReply);
                }
                return;
            }

            uint replyId = message.ExtendedFormat
                ? ((message.Id + 1u) & 0x1FFFFFFFu)
                : ((message.Id + 1u) & 0x7FFu);

            var reply = new CANMessageFrame(
                replyId,
                message.Data ?? Array.Empty<byte>(),
                message.ExtendedFormat,
                false,
                message.FDFormat,
                message.BitRateSwitch);

            FrameSent?.Invoke(reply);
        }

        public void Reset()
        {
            HoldRtrReply = false;
            deferredRtrReplies.Clear();
        }

        private readonly Queue<CANMessageFrame> deferredRtrReplies = new Queue<CANMessageFrame>();
        private static readonly byte[] RtrResponsePattern = { 0xAA, 0xBB, 0xCC, 0xDD, 0x11, 0x22, 0x33, 0x44 };
    }
}
