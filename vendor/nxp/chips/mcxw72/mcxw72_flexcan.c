/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_flexcan.c
 *
 * SocketCAN network driver (can0) for NXP MCXW727C FlexCAN0
 * (PTC4 = CAN0_TX ALT3, PTC5 = CAN0_RX ALT3, TJA1462AT transceiver, IRQ 47).
 *
 * Supports Classic CAN 2.0A/B (11-bit standard, 29-bit extended, RTR, up to
 * 8-byte payload, 500 kbps) with MB0..7 RX and MB8..15 TX.
 ****************************************************************************/

#include <nuttx/config.h>

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <errno.h>
#include <debug.h>
#include <syslog.h>

#include <net/if.h>
#include <nuttx/arch.h>
#include <nuttx/clock.h>
#include <nuttx/irq.h>
#include <nuttx/wqueue.h>
#include <nuttx/can.h>
#include <nuttx/net/net.h>
#include <nuttx/net/netdev.h>
#include <nuttx/net/can.h>
#include <nuttx/net/ioctl.h>
#include <arch/irq.h>

#include "arm_internal.h"
#include "hardware/mcxw72_memorymap.h"
#include "mcxw72_clock.h"
#include "mcxw72_flexcan.h"

#ifdef CONFIG_MCXW72_FLEXCAN0

/* FlexCAN0 Register Offsets */

#define FLEXCAN_MCR_OFF         0x0000u
#define FLEXCAN_CTRL1_OFF       0x0004u
#define FLEXCAN_TIMER_OFF       0x0008u
#define FLEXCAN_RXMGMASK_OFF    0x0010u
#define FLEXCAN_RX14MASK_OFF    0x0014u
#define FLEXCAN_RX15MASK_OFF    0x0018u
#define FLEXCAN_ESR1_OFF        0x0020u
#define FLEXCAN_IMASK2_OFF      0x0024u
#define FLEXCAN_IMASK1_OFF      0x0028u
#define FLEXCAN_IFLAG2_OFF      0x002Cu
#define FLEXCAN_IFLAG1_OFF      0x0030u
#define FLEXCAN_CTRL2_OFF       0x0034u
#define FLEXCAN_CBT_OFF         0x0050u
#define FLEXCAN_MB_OFF          0x0080u
#define FLEXCAN_RXIMR_OFF(n)    (0x0880u + ((uint32_t)(n) * 4u))
#define FLEXCAN_FDCTRL_OFF      0x0C00u
#define FLEXCAN_FDCBT_OFF       0x0C04u

/* MCR bits */

#define FLEXCAN_MCR_MAXMB(n)    ((uint32_t)(n) & 0x7Fu)
#define FLEXCAN_MCR_FDEN        (1u << 11)
#define FLEXCAN_MCR_AEN         (1u << 12)
#define FLEXCAN_MCR_IRMQ        (1u << 16)
#define FLEXCAN_MCR_SRXDIS      (1u << 17)
#define FLEXCAN_MCR_LPMACK      (1u << 20)
#define FLEXCAN_MCR_WRNEN       (1u << 21)
#define FLEXCAN_MCR_SUPV        (1u << 23)
#define FLEXCAN_MCR_FRZACK      (1u << 24)
#define FLEXCAN_MCR_SOFTRST     (1u << 25)
#define FLEXCAN_MCR_NOTRDY      (1u << 27)
#define FLEXCAN_MCR_HALT        (1u << 28)
#define FLEXCAN_MCR_RFEN        (1u << 29)
#define FLEXCAN_MCR_FRZ         (1u << 30)
#define FLEXCAN_MCR_MDIS        (1u << 31)

/* CTRL1 bits */

#define FLEXCAN_CTRL1_PROPSEG(x) (((uint32_t)(x) & 0x7u) << 0)
#define FLEXCAN_CTRL1_LOM        (1u << 3)
#define FLEXCAN_CTRL1_LBUF       (1u << 4)
#define FLEXCAN_CTRL1_LPB        (1u << 12)
#define FLEXCAN_CTRL1_CLKSRC     (1u << 13)
#define FLEXCAN_CTRL1_PSEG2(x)   (((uint32_t)(x) & 0x7u) << 16)
#define FLEXCAN_CTRL1_PSEG1(x)   (((uint32_t)(x) & 0x7u) << 19)
#define FLEXCAN_CTRL1_RJW(x)     (((uint32_t)(x) & 0x3u) << 22)
#define FLEXCAN_CTRL1_PRESDIV(x) (((uint32_t)(x) & 0xFFu) << 24)

/* CTRL2 bits */

#define FLEXCAN_CTRL2_EACEN      (1u << 16)
#define FLEXCAN_CTRL2_RRS        (1u << 17)

/* Message Buffer CS field layout (16-byte Classic CAN MB) */

#define MB_CS_DLC_SHIFT         16u
#define MB_CS_DLC_MASK          (0xFu << 16)
#define MB_CS_RTR               (1u << 20)
#define MB_CS_IDE               (1u << 21)
#define MB_CS_SRR               (1u << 22)
#define MB_CS_CODE_SHIFT        24u
#define MB_CS_CODE_MASK         (0xFu << 24)
#define MB_CS_EDL               (1u << 31)

#define MB_CODE_RX_INACTIVE     0x0u
#define MB_CODE_RX_EMPTY        0x4u
#define MB_CODE_RX_FULL         0x2u
#define MB_CODE_RX_OVERRUN      0x6u
#define MB_CODE_TX_INACTIVE     0x8u
#define MB_CODE_TX_DATA         0xCu

#define MB_ID_STD_SHIFT         18u
#define MB_ID_STD_MASK          0x7FFu
#define MB_ID_EXT_MASK          0x1FFFFFFFu

#define FLEXCAN_RXMB_COUNT      8u
#define FLEXCAN_TXMB_COUNT      8u
#define FLEXCAN_TOTAL_MB        (FLEXCAN_RXMB_COUNT + FLEXCAN_TXMB_COUNT)
#define FLEXCAN_MB_STRIDE       16u /* 16 bytes per Classic CAN MB */
#define FLEXCAN_RTR_TIMEOUT_MS  500u /* Bounded RTR TX->RX MB ownership window */

#define FLEXCAN_RX_IFLAG_MASK   ((1u << FLEXCAN_RXMB_COUNT) - 1u)
#define FLEXCAN_TX_IFLAG_MASK   (((1u << FLEXCAN_TXMB_COUNT) - 1u) << FLEXCAN_RXMB_COUNT)

struct mcxw72_can_buf_s
{
  struct can_frame frame;
  uint8_t          extra[16]; /* Guard padding for optional SocketCAN cmsg */
};

struct mcxw72_can_s
{
  struct net_driver_s     dev;
  uintptr_t               base;
  int                     irq;
  struct work_s           irqwork;
  struct work_s           txwork;
  struct work_s           rtrwork;
  struct mcxw72_can_buf_s txbuf;
  struct mcxw72_can_buf_s rxbuf;
  struct can_frame        pending_tx;
  clock_t                 rtr_deadline[FLEXCAN_TXMB_COUNT];
  uint16_t                arbi_bitrate;  /* Nominal bitrate in kbit/s */
  uint16_t                arbi_samplep;  /* Nominal sample point in % */
  uint8_t                 presdiv;
  uint8_t                 propseg;
  uint8_t                 pseg1;
  uint8_t                 pseg2;
  uint8_t                 rjw;
  uint8_t                 rtr_pending_mask;
  bool                    pending_valid;
  bool                    bifup;
  bool                    loopback;
};

static struct mcxw72_can_s g_flexcan0;
static void flexcan_rtr_reap_work(void *arg);
static void flexcan_drain_tx(struct mcxw72_can_s *priv);

/* Compute validated FlexCAN0 CTRL1 nominal timing from 48 MHz peripheral clock
 * (16 TQ/bit). Supported nominal rates: 125, 250, 500 (default), 1000 kbit/s;
 * sample points: 0/75 (75.0%) or 87/88 (87.5%). */

static int flexcan_calc_nominal_timing(uint16_t bitrate_kbps,
                                       uint16_t samplep_pct,
                                       uint16_t *out_samplep,
                                       uint8_t *out_presdiv,
                                       uint8_t *out_propseg,
                                       uint8_t *out_pseg1,
                                       uint8_t *out_pseg2,
                                       uint8_t *out_rjw)
{
  uint8_t presdiv;
  uint8_t propseg;
  uint8_t pseg1;
  uint8_t pseg2;
  uint8_t rjw = 1u;
  uint16_t norm_sp;

  switch (bitrate_kbps)
    {
      case 125u:
        presdiv = 23u; /* 48 MHz / (24 * 16) = 125 kbit/s */
        break;
      case 250u:
        presdiv = 11u; /* 48 MHz / (12 * 16) = 250 kbit/s */
        break;
      case 500u:
        presdiv = 5u;  /* 48 MHz / (6 * 16)  = 500 kbit/s */
        break;
      case 1000u:
        presdiv = 2u;  /* 48 MHz / (3 * 16)  = 1000 kbit/s */
        break;
      default:
        return -EINVAL;
    }

  if (samplep_pct == 0u || samplep_pct == 75u)
    {
      /* SYNC(1) + PROPSEG(5->6) + PSEG1(4->5) + PSEG2(3->4) = 16 TQ -> 75.0% */

      propseg = 5u;
      pseg1   = 4u;
      pseg2   = 3u;
      norm_sp = 75u;
    }
  else if (samplep_pct == 87u || samplep_pct == 88u)
    {
      /* SYNC(1) + PROPSEG(6->7) + PSEG1(5->6) + PSEG2(1->2) = 16 TQ -> 87.5% */

      propseg = 6u;
      pseg1   = 5u;
      pseg2   = 1u;
      norm_sp = 87u;
    }
  else
    {
      return -EINVAL;
    }

  *out_samplep = norm_sp;
  *out_presdiv = presdiv;
  *out_propseg = propseg;
  *out_pseg1   = pseg1;
  *out_pseg2   = pseg2;
  *out_rjw     = rjw;
  return OK;
}

static inline uintptr_t flexcan_mb_addr(uintptr_t base, uint32_t idx)
{
  return base + FLEXCAN_MB_OFF + (idx * FLEXCAN_MB_STRIDE);
}

static int flexcan_wait_mcr_mask(uintptr_t base, uint32_t mask,
                                 uint32_t expected)
{
  uint32_t timeout = 200000u;
  bool done = false;

  while (timeout > 0u)
    {
      if ((getreg32(base + FLEXCAN_MCR_OFF) & mask) == expected)
        {
          done = true;
          break;
        }
      timeout--;
    }

  return done ? OK : -ETIMEDOUT;
}

static int flexcan_enter_freeze(uintptr_t base)
{
  modifyreg32(base + FLEXCAN_MCR_OFF, 0u, FLEXCAN_MCR_FRZ | FLEXCAN_MCR_HALT);
  return flexcan_wait_mcr_mask(base, FLEXCAN_MCR_FRZACK, FLEXCAN_MCR_FRZACK);
}

static int flexcan_exit_freeze(uintptr_t base)
{
  modifyreg32(base + FLEXCAN_MCR_OFF, FLEXCAN_MCR_FRZ | FLEXCAN_MCR_HALT, 0u);
  return flexcan_wait_mcr_mask(base, FLEXCAN_MCR_FRZACK, 0u);
}

static int flexcan_hw_init(struct mcxw72_can_s *priv)
{
  uintptr_t base = priv->base;
  uint32_t i;
  int ret;

  /* Enable module (clear MDIS) and wait until out of low-power mode */

  modifyreg32(base + FLEXCAN_MCR_OFF, FLEXCAN_MCR_MDIS, 0u);
  ret = flexcan_wait_mcr_mask(base, FLEXCAN_MCR_LPMACK, 0u);
  if (ret < 0)
    {
      return ret;
    }

  /* Enter freeze mode before soft reset & configuration */

  ret = flexcan_enter_freeze(base);
  if (ret < 0)
    {
      return ret;
    }

  /* Soft reset controller */

  modifyreg32(base + FLEXCAN_MCR_OFF, 0u, FLEXCAN_MCR_SOFTRST);
  ret = flexcan_wait_mcr_mask(base, FLEXCAN_MCR_SOFTRST, 0u);
  if (ret < 0)
    {
      return ret;
    }

  /* Re-confirm freeze mode after reset */

  ret = flexcan_enter_freeze(base);
  if (ret < 0)
    {
      return ret;
    }

  /* Configure MCR: MAXMB = 15 (16 MBs), IRMQ = 1 (individual masks),
   * SRXDIS = 1 (disable self-reception unless loopback is enabled). */

  uint32_t mcr = FLEXCAN_MCR_FRZ | FLEXCAN_MCR_HALT |
                 FLEXCAN_MCR_SUPV | FLEXCAN_MCR_IRMQ |
                 FLEXCAN_MCR_MAXMB(FLEXCAN_TOTAL_MB - 1u);
  if (!priv->loopback)
    {
      mcr |= FLEXCAN_MCR_SRXDIS;
    }
  putreg32(mcr, base + FLEXCAN_MCR_OFF);

  /* Program validated nominal bit timing from 48 MHz peripheral clock
   * (16 TQ/bit; default 500 kbps @ 75.0% SP: PRESDIV=5, PROPSEG=5,
   * PSEG1=4, PSEG2=3, RJW=1). */

  uint32_t ctrl1 = FLEXCAN_CTRL1_CLKSRC |
                   FLEXCAN_CTRL1_PRESDIV(priv->presdiv) |
                   FLEXCAN_CTRL1_RJW(priv->rjw) |
                   FLEXCAN_CTRL1_PSEG1(priv->pseg1) |
                   FLEXCAN_CTRL1_PSEG2(priv->pseg2) |
                   FLEXCAN_CTRL1_PROPSEG(priv->propseg);
  if (priv->loopback)
    {
      ctrl1 |= FLEXCAN_CTRL1_LPB;
    }
  putreg32(ctrl1, base + FLEXCAN_CTRL1_OFF);
  putreg32(FLEXCAN_CTRL2_EACEN | FLEXCAN_CTRL2_RRS, base + FLEXCAN_CTRL2_OFF);

  /* Accept all IDs (promiscuous RX masks; SocketCAN filters in upper layer) */

  putreg32(0u, base + FLEXCAN_RXMGMASK_OFF);
  putreg32(0u, base + FLEXCAN_RX14MASK_OFF);
  putreg32(0u, base + FLEXCAN_RX15MASK_OFF);

  for (i = 0u; i < FLEXCAN_TOTAL_MB; i++)
    {
      uintptr_t mb = flexcan_mb_addr(base, i);
      /* Promiscuous individual masks on dedicated RX MB0..7; exact 29-bit ID
       * masks on TX MB8..15 so RTR-switched RX_EMPTY mailboxes match only the
       * requested remote ID on real silicon (IRMQ = 1). */

      putreg32(i < FLEXCAN_RXMB_COUNT ? 0u : MB_ID_EXT_MASK,
               base + FLEXCAN_RXIMR_OFF(i));
      putreg32(0u, mb + 4u);
      putreg32(0u, mb + 8u);
      putreg32(0u, mb + 12u);
      if (i < FLEXCAN_RXMB_COUNT)
        {
          /* Configure MB 0..3 for standard ID RX and MB 4..7 for extended ID RX */

          uint32_t cs = (MB_CODE_RX_EMPTY << MB_CS_CODE_SHIFT);
          if (i >= (FLEXCAN_RXMB_COUNT / 2u))
            {
              cs |= MB_CS_IDE;
            }
          putreg32(cs, mb + 0u);
        }
      else
        {
          putreg32(MB_CODE_TX_INACTIVE << MB_CS_CODE_SHIFT, mb + 0u);
        }
    }

  /* Clear MB0..31 interrupt flags and enable RX + TX MB interrupts.
   * Note: MCXW727C FlexCAN0 implements 32 MBs (IFLAG1/IMASK1 only);
   * accessing reserved IFLAG2/IMASK2 (0x24/0x2C) causes a BusFault on silicon. */

  putreg32(0xFFFFFFFFu, base + FLEXCAN_IFLAG1_OFF);
  putreg32(FLEXCAN_RX_IFLAG_MASK | FLEXCAN_TX_IFLAG_MASK,
           base + FLEXCAN_IMASK1_OFF);

  return OK;
}

static void flexcan_schedule_rtr_reap(struct mcxw72_can_s *priv)
{
  clock_t now;
  sclock_t min_delay = -1;
  uint32_t idx;

  if (priv->rtr_pending_mask == 0u)
    {
      return;
    }

  now = clock_systime_ticks();
  for (idx = 0u; idx < FLEXCAN_TXMB_COUNT; idx++)
    {
      if ((priv->rtr_pending_mask & (1u << idx)) == 0u)
        {
          continue;
        }

      sclock_t rem = (sclock_t)(priv->rtr_deadline[idx] - now);
      if (rem < 1)
        {
          rem = 1;
        }
      if (min_delay < 0 || rem < min_delay)
        {
          min_delay = rem;
        }
    }

  if (min_delay >= 1)
    {
      work_cancel(LPWORK, &priv->rtrwork);
      work_queue(LPWORK, &priv->rtrwork, flexcan_rtr_reap_work,
                 priv, (clock_t)min_delay);
    }
}

static bool flexcan_reap_expired_rtr(struct mcxw72_can_s *priv)
{
  clock_t now;
  uint32_t idx;
  bool reclaimed = false;

  if (priv->rtr_pending_mask == 0u)
    {
      return false;
    }

  now = clock_systime_ticks();
  for (idx = 0u; idx < FLEXCAN_TXMB_COUNT; idx++)
    {
      if ((priv->rtr_pending_mask & (1u << idx)) == 0u)
        {
          continue;
        }

      uint32_t mbi = FLEXCAN_RXMB_COUNT + idx;
      uintptr_t mb = flexcan_mb_addr(priv->base, mbi);
      uint32_t code = (getreg32(mb + 0u) & MB_CS_CODE_MASK) >> MB_CS_CODE_SHIFT;

      if (code == MB_CODE_TX_INACTIVE)
        {
          priv->rtr_pending_mask &= (uint8_t)~(1u << idx);
          continue;
        }

      if (code == MB_CODE_RX_FULL || code == MB_CODE_RX_OVERRUN)
        {
          /* Remote response already arrived; leave for flexcan_irq_work() */

          continue;
        }

      if (code == MB_CODE_RX_EMPTY &&
          (sclock_t)(now - priv->rtr_deadline[idx]) >= 0)
        {
          bool mb_reclaimed = false;
          irqstate_t flags = up_irq_save();
          uint32_t cur_code = (getreg32(mb + 0u) & MB_CS_CODE_MASK) >>
                              MB_CS_CODE_SHIFT;

          /* Re-verify under IRQ lock so a racing RX_FULL response is never lost */

          if (cur_code == MB_CODE_RX_EMPTY)
            {
              putreg32(MB_CODE_TX_INACTIVE << MB_CS_CODE_SHIFT, mb + 0u);
              putreg32(1u << mbi, priv->base + FLEXCAN_IFLAG1_OFF);
              priv->rtr_pending_mask &= (uint8_t)~(1u << idx);
              mb_reclaimed = true;
              reclaimed = true;
            }
          up_irq_restore(flags);

          if (mb_reclaimed)
            {
              syslog(LOG_WARNING,
                     "WARNING: FlexCAN0 reclaimed timed-out RTR MB%lu\n",
                     (unsigned long)mbi);
            }
        }
    }

  return reclaimed;
}

static void flexcan_rtr_reap_work(void *arg)
{
  struct mcxw72_can_s *priv = (struct mcxw72_can_s *)arg;

  net_lock();
  if (priv->bifup)
    {
      bool freed = flexcan_reap_expired_rtr(priv);
      if (priv->rtr_pending_mask != 0u)
        {
          flexcan_schedule_rtr_reap(priv);
        }
      if (freed)
        {
          flexcan_drain_tx(priv);
        }
    }
  net_unlock();
}

static int flexcan_find_free_txmb(struct mcxw72_can_s *priv)
{
  uint32_t pass;
  uint32_t mbi;

  /* Only TX mailboxes in MB_CODE_TX_INACTIVE (0x8) are free; mailboxes in
   * TX_DATA (0xC) or active RTR-switched RX_EMPTY/RX_FULL/RX_OVERRUN are
   * occupied. If all 8 are occupied, attempt to reap expired RTR mailboxes. */

  for (pass = 0u; pass < 2u; pass++)
    {
      for (mbi = FLEXCAN_RXMB_COUNT; mbi < FLEXCAN_TOTAL_MB; mbi++)
        {
          uintptr_t cand = flexcan_mb_addr(priv->base, mbi);
          uint32_t code = (getreg32(cand) & MB_CS_CODE_MASK) >> MB_CS_CODE_SHIFT;
          if (code == MB_CODE_TX_INACTIVE)
            {
              return (int)mbi;
            }
        }

      if (pass == 0u && !flexcan_reap_expired_rtr(priv))
        {
          break;
        }
    }

  return -1;
}

static int flexcan_transmit_frame(struct mcxw72_can_s *priv,
                                  const struct can_frame *frame)
{
  int mbi;
  uintptr_t mb;

  if (frame == NULL || frame->can_dlc > CAN_MAX_DLEN)
    {
      /* Upstream NuttX can_sendmsg() validates iov_len == CAN_MTU before
       * polling and does not propagate post-poll driver errors to write();
       * reject malformed Classic CAN DLC here with syslog error + TX error stat. */

      syslog(LOG_ERR,
             "ERROR: FlexCAN0 invalid Classic CAN DLC %u (max %u)\n",
             frame ? frame->can_dlc : 0xffu, CAN_MAX_DLEN);
      NETDEV_TXERRORS(&priv->dev);
      return -EINVAL;
    }

  mbi = flexcan_find_free_txmb(priv);
  if (mbi < 0)
    {
      return -EBUSY;
    }

  mb = flexcan_mb_addr(priv->base, (uint32_t)mbi);

  /* Clear stale flag and keep MB inactive while populating ID and payload */

  putreg32(MB_CODE_TX_INACTIVE << MB_CS_CODE_SHIFT, mb + 0u);
  putreg32(1u << (uint32_t)mbi, priv->base + FLEXCAN_IFLAG1_OFF);

  uint32_t cs = (MB_CODE_TX_DATA << MB_CS_CODE_SHIFT) |
                (((uint32_t)frame->can_dlc << MB_CS_DLC_SHIFT) & MB_CS_DLC_MASK);
  uint32_t id;

  if ((frame->can_id & CAN_EFF_FLAG) != 0u)
    {
      cs |= MB_CS_IDE | MB_CS_SRR;
      id  = frame->can_id & MB_ID_EXT_MASK;
    }
  else
    {
      id  = (frame->can_id & MB_ID_STD_MASK) << MB_ID_STD_SHIFT;
    }

  if ((frame->can_id & CAN_RTR_FLAG) != 0u)
    {
      uint32_t idx = (uint32_t)mbi - FLEXCAN_RXMB_COUNT;
      cs |= MB_CS_RTR;
      priv->rtr_deadline[idx] = clock_systime_ticks() +
                                MSEC2TICK(FLEXCAN_RTR_TIMEOUT_MS);
      priv->rtr_pending_mask |= (uint8_t)(1u << idx);
      flexcan_schedule_rtr_reap(priv);
    }
  else
    {
      uint32_t idx = (uint32_t)mbi - FLEXCAN_RXMB_COUNT;
      priv->rtr_pending_mask &= (uint8_t)~(1u << idx);
    }

  uint32_t w0 = ((uint32_t)frame->data[0] << 24) |
                ((uint32_t)frame->data[1] << 16) |
                ((uint32_t)frame->data[2] << 8)  |
                ((uint32_t)frame->data[3]);
  uint32_t w1 = ((uint32_t)frame->data[4] << 24) |
                ((uint32_t)frame->data[5] << 16) |
                ((uint32_t)frame->data[6] << 8)  |
                ((uint32_t)frame->data[7]);

  putreg32(id, mb + 4u);
  putreg32(w0, mb + 8u);
  putreg32(w1, mb + 12u);

  /* Writing CS with MB_CODE_TX_DATA triggers hardware transmission */

  putreg32(cs, mb + 0u);

  NETDEV_TXPACKETS(&priv->dev);
  return OK;
}

static int flexcan_txpoll(struct net_driver_s *dev)
{
  struct mcxw72_can_s *priv = (struct mcxw72_can_s *)dev->d_private;
  int ret;

  if (dev->d_len == 0u)
    {
      return 0;
    }

  if (dev->d_len != sizeof(struct can_frame) || dev->d_buf == NULL)
    {
      NETDEV_TXERRORS(&priv->dev);
      return 1;
    }

  ret = flexcan_transmit_frame(priv, (const struct can_frame *)dev->d_buf);
  if (ret == -EBUSY)
    {
      /* Defensive preservation: never silently drop an accepted frame */

      memcpy(&priv->pending_tx, dev->d_buf, sizeof(priv->pending_tx));
      priv->pending_valid = true;
      return 1;
    }

  if (ret < 0)
    {
      return 1;
    }

  /* Stop polling immediately if all 8 TX mailboxes are now occupied so NuttX
   * retains subsequent frames in the socket layer until a TX IRQ frees space. */

  return (flexcan_find_free_txmb(priv) >= 0) ? 0 : 1;
}

static int flexcan_txpoll_down(struct net_driver_s *dev)
{
  NETDEV_TXERRORS(dev);
  dev->d_len = 0;
  return 0;
}

static void flexcan_reject_down_tx(struct mcxw72_can_s *priv)
{
  /* Upstream NuttX can_sendmsg() does not check IFF_UP before blocking on
   * CAN_POLL. While the interface is DOWN, temporarily set d_pktsize=0
   * atomically under net_lock() during devif_poll() so devif_send() fails
   * immediately with -EMSGSIZE, unblocking waiting callers with an error
   * and preventing stale frames from escaping onto the bus after ifup. */

  uint16_t saved_pktsize = priv->dev.d_pktsize;

  priv->dev.d_pktsize = 0;
  priv->dev.d_buf     = (uint8_t *)&priv->txbuf.frame;
  priv->dev.d_len     = 0;
  priv->dev.d_sndlen  = 0;
  devif_poll(&priv->dev, flexcan_txpoll_down);
  priv->dev.d_pktsize = saved_pktsize;
}

static void flexcan_drain_tx(struct mcxw72_can_s *priv)
{
  if (!priv->bifup)
    {
      flexcan_reject_down_tx(priv);
      return;
    }

  if (priv->pending_valid)
    {
      if (flexcan_find_free_txmb(priv) >= 0 &&
          flexcan_transmit_frame(priv, &priv->pending_tx) == OK)
        {
          priv->pending_valid = false;
        }
    }

  if (!priv->pending_valid && flexcan_find_free_txmb(priv) >= 0)
    {
      priv->dev.d_buf    = (uint8_t *)&priv->txbuf.frame;
      priv->dev.d_len    = 0;
      priv->dev.d_sndlen = 0;
      devif_poll(&priv->dev, flexcan_txpoll);
    }
}

static void flexcan_deliver_rx(struct mcxw72_can_s *priv, uint32_t cs,
                               uint32_t id, uint32_t w0, uint32_t w1)
{
  struct can_frame *frame = &priv->rxbuf.frame;
  uint8_t dlc;

  memset(frame, 0, sizeof(*frame));

  if ((cs & MB_CS_IDE) != 0u)
    {
      frame->can_id = (id & MB_ID_EXT_MASK) | CAN_EFF_FLAG;
    }
  else
    {
      frame->can_id = (id >> MB_ID_STD_SHIFT) & MB_ID_STD_MASK;
    }

  if ((cs & MB_CS_RTR) != 0u)
    {
      frame->can_id |= CAN_RTR_FLAG;
    }

  dlc = (uint8_t)((cs & MB_CS_DLC_MASK) >> MB_CS_DLC_SHIFT);
  if (dlc > CAN_MAX_DLEN)
    {
      dlc = CAN_MAX_DLEN;
    }
  frame->can_dlc = dlc;

  frame->data[0] = (uint8_t)((w0 >> 24) & 0xFFu);
  frame->data[1] = (uint8_t)((w0 >> 16) & 0xFFu);
  frame->data[2] = (uint8_t)((w0 >> 8)  & 0xFFu);
  frame->data[3] = (uint8_t)(w0 & 0xFFu);
  frame->data[4] = (uint8_t)((w1 >> 24) & 0xFFu);
  frame->data[5] = (uint8_t)((w1 >> 16) & 0xFFu);
  frame->data[6] = (uint8_t)((w1 >> 8)  & 0xFFu);
  frame->data[7] = (uint8_t)(w1 & 0xFFu);

  priv->dev.d_buf = (uint8_t *)frame;
  priv->dev.d_len = sizeof(struct can_frame);

  NETDEV_RXPACKETS(&priv->dev);
  can_input(&priv->dev);

  priv->dev.d_buf = (uint8_t *)&priv->txbuf.frame;
  priv->dev.d_len = 0;
}

static void flexcan_irq_work(void *arg)
{
  struct mcxw72_can_s *priv = (struct mcxw72_can_s *)arg;
  uint32_t all_mask = FLEXCAN_RX_IFLAG_MASK | FLEXCAN_TX_IFLAG_MASK;
  uint32_t flags;
  uint32_t mbi;
  bool tx_freed = false;

  net_lock();

  if (!priv->bifup)
    {
      net_unlock();
      return;
    }

  while ((flags = (getreg32(priv->base + FLEXCAN_IFLAG1_OFF) &
                   all_mask)) != 0u)
    {
      bool pass_tx_freed = false;

      /* 1. Reap TX completion / RTR-switch events on TX mailboxes (MB 8..15)
       * FIRST and drain any backpressured TX sockets before a burst of RX
       * frames fills SocketCAN readahead IOBs. */

      for (mbi = FLEXCAN_RXMB_COUNT; mbi < FLEXCAN_TOTAL_MB; mbi++)
        {
          if ((flags & (1u << mbi)) == 0u)
            {
              continue;
            }

          uintptr_t mb = flexcan_mb_addr(priv->base, mbi);
          uint32_t cs  = getreg32(mb + 0u);
          uint32_t code = (cs & MB_CS_CODE_MASK) >> MB_CS_CODE_SHIFT;

          if (code == MB_CODE_RX_FULL || code == MB_CODE_RX_OVERRUN)
            {
              /* Deferred to RX phase below so we deliver RX after TX drain */

              continue;
            }

          if (code == MB_CODE_RX_EMPTY)
            {
              /* RTR request finished transmitting and hardware switched this
               * MB to RX_EMPTY to await the matching remote Data response.
               * Clear TX completion flag and keep ownership in RX_EMPTY. */

              putreg32(1u << mbi, priv->base + FLEXCAN_IFLAG1_OFF);
            }
          else
            {
              /* Normal TX completion (MB_CODE_TX_INACTIVE) */

              putreg32(1u << mbi, priv->base + FLEXCAN_IFLAG1_OFF);
              if (code == MB_CODE_TX_INACTIVE)
                {
                  pass_tx_freed = true;
                }
            }
        }

      if (pass_tx_freed)
        {
          flexcan_drain_tx(priv);
        }

      /* 2. Drain dedicated RX mailboxes (MB 0..7) */

      for (mbi = 0u; mbi < FLEXCAN_RXMB_COUNT; mbi++)
        {
          if ((flags & (1u << mbi)) == 0u)
            {
              continue;
            }

          uintptr_t mb = flexcan_mb_addr(priv->base, mbi);
          uint32_t cs  = getreg32(mb + 0u);
          uint32_t id  = getreg32(mb + 4u);
          uint32_t w0  = getreg32(mb + 8u);
          uint32_t w1  = getreg32(mb + 12u);

          /* Read TIMER register to unlock RX mailbox per FlexCAN RM */

          (void)getreg32(priv->base + FLEXCAN_TIMER_OFF);

          /* Clear IFLAG1 BEFORE rearming RX_EMPTY */

          putreg32(1u << mbi, priv->base + FLEXCAN_IFLAG1_OFF);

          uint32_t rearm = (MB_CODE_RX_EMPTY << MB_CS_CODE_SHIFT);
          if (mbi >= (FLEXCAN_RXMB_COUNT / 2u))
            {
              rearm |= MB_CS_IDE;
            }
          putreg32(rearm, mb + 0u);

          flexcan_deliver_rx(priv, cs, id, w0, w1);
        }

      /* 3. Drain remote Data responses received into RTR-switched TX MBs */

      for (mbi = FLEXCAN_RXMB_COUNT; mbi < FLEXCAN_TOTAL_MB; mbi++)
        {
          if ((flags & (1u << mbi)) == 0u)
            {
              continue;
            }

          uintptr_t mb = flexcan_mb_addr(priv->base, mbi);
          uint32_t cs  = getreg32(mb + 0u);
          uint32_t code = (cs & MB_CS_CODE_MASK) >> MB_CS_CODE_SHIFT;

          if (code == MB_CODE_RX_FULL || code == MB_CODE_RX_OVERRUN)
            {
              uint32_t id = getreg32(mb + 4u);
              uint32_t w0 = getreg32(mb + 8u);
              uint32_t w1 = getreg32(mb + 12u);

              (void)getreg32(priv->base + FLEXCAN_TIMER_OFF);
              putreg32(1u << mbi, priv->base + FLEXCAN_IFLAG1_OFF);
              putreg32(MB_CODE_TX_INACTIVE << MB_CS_CODE_SHIFT, mb + 0u);
              priv->rtr_pending_mask &= (uint8_t)~(1u << (mbi - FLEXCAN_RXMB_COUNT));

              flexcan_deliver_rx(priv, cs, id, w0, w1);
              tx_freed = true;
            }
        }
    }

  /* Re-enable RX + TX MB interrupts after draining */

  modifyreg32(priv->base + FLEXCAN_IMASK1_OFF, 0u, all_mask);

  if (tx_freed)
    {
      flexcan_drain_tx(priv);
    }

  net_unlock();
}

static void flexcan_txavail_work(void *arg)
{
  struct mcxw72_can_s *priv = (struct mcxw72_can_s *)arg;

  net_lock();
  flexcan_drain_tx(priv);
  net_unlock();
}

static int flexcan_interrupt(int irq, void *context, void *arg)
{
  struct mcxw72_can_s *priv = (struct mcxw72_can_s *)arg;
  uint32_t all_mask = FLEXCAN_RX_IFLAG_MASK | FLEXCAN_TX_IFLAG_MASK;
  uint32_t iflag1 = getreg32(priv->base + FLEXCAN_IFLAG1_OFF);
  UNUSED(irq);
  UNUSED(context);

  if ((iflag1 & all_mask) != 0u)
    {
      /* Mask MB IRQs until workqueue drains both RX and TX/RTR events */

      modifyreg32(priv->base + FLEXCAN_IMASK1_OFF, all_mask, 0u);
      if (work_available(&priv->irqwork))
        {
          work_queue(LPWORK, &priv->irqwork, flexcan_irq_work, priv, 0);
        }
    }

  return OK;
}

static int flexcan_ifup(struct net_driver_s *dev)
{
  struct mcxw72_can_s *priv = (struct mcxw72_can_s *)dev->d_private;
  int ret;

  up_disable_irq(priv->irq);
  priv->bifup            = false;
  priv->pending_valid    = false;
  priv->rtr_pending_mask = 0u;
  work_cancel(LPWORK, &priv->txwork);
  work_cancel(LPWORK, &priv->rtrwork);

  /* Reject any stale DOWN-stage TX callbacks before enabling the controller
   * and publishing bifup = true, closing any concurrent ifup escape window. */

  flexcan_reject_down_tx(priv);

  ret = flexcan_hw_init(priv);
  if (ret < 0)
    {
      syslog(LOG_ERR, "ERROR: FlexCAN0 hw init failed: %d\n", ret);
      return ret;
    }

  ret = flexcan_exit_freeze(priv->base);
  if (ret < 0)
    {
      syslog(LOG_ERR, "ERROR: FlexCAN0 exit freeze failed: %d\n", ret);
      return ret;
    }

  priv->dev.d_buf = (uint8_t *)&priv->txbuf.frame;
  priv->bifup     = true;
  netdev_carrier_on(&priv->dev);
  up_enable_irq(priv->irq);
  return OK;
}

static void flexcan_finalize_down(struct mcxw72_can_s *priv)
{
  irqstate_t flags;

  flags = up_irq_save();
  priv->bifup            = false;
  priv->pending_valid    = false;
  priv->rtr_pending_mask = 0u;
  putreg32(0u, priv->base + FLEXCAN_IMASK1_OFF);
  work_cancel(LPWORK, &priv->irqwork);
  work_cancel(LPWORK, &priv->txwork);
  work_cancel(LPWORK, &priv->rtrwork);
  up_irq_restore(flags);

  flexcan_reject_down_tx(priv);
}

static int flexcan_ifdown(struct net_driver_s *dev)
{
  struct mcxw72_can_s *priv = (struct mcxw72_can_s *)dev->d_private;
  irqstate_t flags;
  int ret;

  /* Pause interrupt delivery while attempting hardware freeze so a freeze
   * timeout can roll back cleanly to a fully operational UP state. */

  flags = up_irq_save();
  up_disable_irq(priv->irq);
  putreg32(0u, priv->base + FLEXCAN_IMASK1_OFF);
  up_irq_restore(flags);

  ret = flexcan_enter_freeze(priv->base);
  if (ret < 0)
    {
      /* NuttX netdev_ifdown() retains IFF_UP when d_ifdown() returns an error.
       * Attempt to exit freeze and verify controller recovery; only declare
       * operational UP if exit-freeze succeeds. */

      int rb_ret;

      syslog(LOG_ERR,
             "ERROR: FlexCAN0 enter freeze on ifdown failed: %d (rolling back)\n",
             ret);
      rb_ret = flexcan_exit_freeze(priv->base);
      if (rb_ret < 0)
        {
          /* Both freeze entry and rollback exit failed (stuck controller).
           * Finalize driver DOWN state, emit exactly one NETDEV_DOWN carrier
           * notification via netdev_carrier_off() so poll/select waiters wake
           * with POLLHUP|POLLERR (note: upstream NuttX can_recvmsg() only
           * subscribes to CAN_NEWDATA|CAN_POLL, so indefinite blocking recv
           * requires SO_RCVTIMEO or poll()), and clear IFF_UP so direct ifup
           * can soft-reset and recover. Ordinary ifdown returns OK and lets
           * netdev_ifdown() emit NETDEV_DOWN once without duplication. */

          syslog(LOG_ERR,
                 "ERROR: FlexCAN0 ifdown rollback exit-freeze failed: %d "
                 "(controller stuck; forcing interface DOWN)\n",
                 rb_ret);
          flexcan_finalize_down(priv);
          netdev_carrier_off(&priv->dev);
          dev->d_flags &= ~IFF_UP;
          return ret;
        }

      flags = up_irq_save();
      putreg32(FLEXCAN_RX_IFLAG_MASK | FLEXCAN_TX_IFLAG_MASK,
               priv->base + FLEXCAN_IMASK1_OFF);
      priv->bifup = true;
      up_enable_irq(priv->irq);
      up_irq_restore(flags);
      return ret;
    }

  /* Hardware is safely frozen: finalize DOWN state and reject waiting TX */

  flexcan_finalize_down(priv);
  return OK;
}

static int flexcan_txavail(struct net_driver_s *dev)
{
  struct mcxw72_can_s *priv = (struct mcxw72_can_s *)dev->d_private;

  /* Reject DOWN-stage submissions synchronously under the caller's network
   * lock so a concurrent ifup can never transmit a DOWN-stage frame. */

  if (!priv->bifup)
    {
      net_lock();
      if (!priv->bifup)
        {
          flexcan_reject_down_tx(priv);
          net_unlock();
          return OK;
        }
      net_unlock();
    }

  if (work_available(&priv->txwork))
    {
      work_queue(LPWORK, &priv->txwork, flexcan_txavail_work, priv, 0);
    }

  return OK;
}

#ifdef CONFIG_NETDEV_IOCTL
static int flexcan_ioctl(struct net_driver_s *dev, int cmd,
                         unsigned long arg)
{
  struct mcxw72_can_s *priv = (struct mcxw72_can_s *)dev->d_private;
  int ret = -ENOTTY;

  switch (cmd)
    {
#ifdef CONFIG_NETDEV_CAN_BITRATE_IOCTL
      case SIOCGCANBITRATE:
        {
          struct can_ioctl_data_s *req =
            (struct can_ioctl_data_s *)((uintptr_t)arg);

          if (req == NULL)
            {
              return -EINVAL;
            }

          req->arbi_bitrate = priv->arbi_bitrate;
          req->arbi_samplep = priv->arbi_samplep;
          req->data_bitrate = 0u;
          req->data_samplep = 0u;
          ret = OK;
        }
        break;

      case SIOCSCANBITRATE:
        {
          struct can_ioctl_data_s *req =
            (struct can_ioctl_data_s *)((uintptr_t)arg);
          uint16_t norm_sp;
          uint8_t presdiv;
          uint8_t propseg;
          uint8_t pseg1;
          uint8_t pseg2;
          uint8_t rjw;

          if (req == NULL)
            {
              return -EINVAL;
            }

          if (priv->bifup || (dev->d_flags & IFF_UP) != 0u)
            {
              return -EBUSY;
            }

          /* Phase 4A.1 Classic CAN only; reject non-zero FD data-phase rate */

          if (req->data_bitrate != 0u || req->data_samplep != 0u)
            {
              return -EINVAL;
            }

          ret = flexcan_calc_nominal_timing(req->arbi_bitrate,
                                            req->arbi_samplep,
                                            &norm_sp, &presdiv,
                                            &propseg, &pseg1,
                                            &pseg2, &rjw);
          if (ret == OK)
            {
              priv->arbi_bitrate = req->arbi_bitrate;
              priv->arbi_samplep = norm_sp;
              priv->presdiv      = presdiv;
              priv->propseg      = propseg;
              priv->pseg1        = pseg1;
              priv->pseg2        = pseg2;
              priv->rjw          = rjw;
            }
        }
        break;
#endif /* CONFIG_NETDEV_CAN_BITRATE_IOCTL */

      default:
        ret = -ENOTTY;
        break;
    }

  return ret;
}
#endif /* CONFIG_NETDEV_IOCTL */

int mcxw72_flexcan_initialize(int intf)
{
  struct mcxw72_can_s *priv;
  int ret;

  if (intf != 0)
    {
      return -EINVAL;
    }

  priv = &g_flexcan0;
  memset(priv, 0, sizeof(*priv));
  priv->base         = MCXW72_CAN0_BASE;
  priv->irq          = MCXW72_IRQ_CAN0;
  priv->arbi_bitrate = 500u;
  priv->arbi_samplep = 75u;
  priv->presdiv      = 5u;
  priv->propseg      = 5u;
  priv->pseg1        = 4u;
  priv->pseg2        = 3u;
  priv->rjw          = 1u;
#ifdef CONFIG_MCXW72_FLEXCAN0_LOOPBACK
  priv->loopback = true;
#endif

  /* Pinmux: PTC4 = CAN0_TX (ALT3), PTC5 = CAN0_RX (ALT3) */

  mcxw72_mrcc_enable(MCXW72_MRCC_PORTC_OFF);
  mcxw72_port_set_pcr(MCXW72_PORTC_BASE, 4u, MCXW72_PORT_PCR_MUX(3u));
  mcxw72_port_set_pcr(MCXW72_PORTC_BASE, 5u,
                      MCXW72_PORT_PCR_MUX(3u) | MCXW72_PORT_PCR_PE |
                      MCXW72_PORT_PCR_PS);

  /* Clock: MRCC_CAN0 = FIRC (96 MHz) / 2 = 48 MHz */

  mcxw72_mrcc_config(MCXW72_MRCC_CAN0_OFF, MCXW72_MRCC_SRC_FRO192M, 1u);

  ret = irq_attach(priv->irq, flexcan_interrupt, priv);
  if (ret < 0)
    {
      nerr("ERROR: irq_attach(CAN0) failed: %d\n", ret);
      return ret;
    }

  priv->dev.d_buf     = (uint8_t *)&priv->txbuf.frame;
  priv->dev.d_ifup    = flexcan_ifup;
  priv->dev.d_ifdown  = flexcan_ifdown;
  priv->dev.d_txavail = flexcan_txavail;
#ifdef CONFIG_NETDEV_IOCTL
  priv->dev.d_ioctl   = flexcan_ioctl;
#endif
  priv->dev.d_private = priv;

  ret = flexcan_hw_init(priv);
  if (ret < 0)
    {
      irq_detach(priv->irq);
      return ret;
    }

  ret = netdev_register(&priv->dev, NET_LL_CAN);
  if (ret < 0)
    {
      nerr("ERROR: netdev_register(can0) failed: %d\n", ret);
      irq_detach(priv->irq);
      return ret;
    }

  return OK;
}

#if !defined(CONFIG_NETDEV_LATEINIT)
void arm_netinitialize(void)
{
  int ret = mcxw72_flexcan_initialize(0);
  if (ret < 0)
    {
      nerr("ERROR: FlexCAN0 early initialization failed: %d\n", ret);
    }
}
#endif

#endif /* CONFIG_MCXW72_FLEXCAN0 */
