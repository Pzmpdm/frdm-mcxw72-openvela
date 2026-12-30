/****************************************************************************
 * vendor/nxp/chips/mcxw72/mcxw72_flexcan.c
 *
 * SocketCAN network driver (can0) for NXP MCXW727C FlexCAN0
 * (PTC4 = CAN0_TX ALT3, PTC5 = CAN0_RX ALT3, TJA1462AT transceiver, IRQ 47).
 *
 * Hardware MB RAM on MCXW727C is 512 bytes (0x080..0x27F, PERI_CAN.h):
 *   - Classic CAN mode (!CONFIG_MCXW72_FLEXCAN0_CANFD):
 *       16 x 16-byte MBs (MB0..7 RX, MB8..15 TX), nominal 125/250/500/1000 kbps
 *   - ISO CAN-FD mode (CONFIG_MCXW72_FLEXCAN0_CANFD):
 *       7 x 72-byte MBs (MB0..3 RX, MB4..6 TX; stride 0x48 = 504 B <= 512 B),
 *       ISO 11898-1:2015 CAN-FD (ISOCANFDEN=1, MBDSR0=3, FDRATE=1),
 *       nominal 125/250/500/1000 kbps (CBT) + data 500/1000/2000/4000 kbps
 *       (FDCBT + automatic TDC in normal bus mode), Classic + FD coexistence.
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

/* FlexCAN0 Register Offsets (MCXW727C PERI_CAN.h) */

#define FLEXCAN_MCR_OFF         0x0000u
#define FLEXCAN_CTRL1_OFF       0x0004u
#define FLEXCAN_TIMER_OFF       0x0008u
#define FLEXCAN_RXMGMASK_OFF    0x0010u
#define FLEXCAN_RX14MASK_OFF    0x0014u
#define FLEXCAN_RX15MASK_OFF    0x0018u
#define FLEXCAN_ESR1_OFF        0x0020u
#define FLEXCAN_IMASK1_OFF      0x0028u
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

#define FLEXCAN_CTRL2_ISOCANFDEN (1u << 12)
#define FLEXCAN_CTRL2_EACEN      (1u << 16)
#define FLEXCAN_CTRL2_RRS        (1u << 17)

/* CBT bits (Extended nominal bit timing for CAN-FD, PERI_CAN.h) */

#define FLEXCAN_CBT_EPSEG2(x)    (((uint32_t)(x) & 0x1Fu) << 0)
#define FLEXCAN_CBT_EPSEG1(x)    (((uint32_t)(x) & 0x1Fu) << 5)
#define FLEXCAN_CBT_EPROPSEG(x)  (((uint32_t)(x) & 0x3Fu) << 10)
#define FLEXCAN_CBT_ERJW(x)      (((uint32_t)(x) & 0x1Fu) << 16)
#define FLEXCAN_CBT_EPRESDIV(x)  (((uint32_t)(x) & 0x3FFu) << 21)
#define FLEXCAN_CBT_BTF          (1u << 31)

/* FDCTRL bits (PERI_CAN.h) */

#define FLEXCAN_FDCTRL_TDCOFF(x) (((uint32_t)(x) & 0x1Fu) << 8)
#define FLEXCAN_FDCTRL_TDCEN     (1u << 15)
#define FLEXCAN_FDCTRL_MBDSR0(x) (((uint32_t)(x) & 0x3u) << 16)
#define FLEXCAN_FDCTRL_FDRATE    (1u << 31)

/* FDCBT bits (PERI_CAN.h: FPROPSEG is literal TQs, NOT +1!) */

#define FLEXCAN_FDCBT_FPSEG2(x)    (((uint32_t)(x) & 0x7u) << 0)
#define FLEXCAN_FDCBT_FPSEG1(x)    (((uint32_t)(x) & 0x7u) << 5)
#define FLEXCAN_FDCBT_FPROPSEG(x)  (((uint32_t)(x) & 0x1Fu) << 10)
#define FLEXCAN_FDCBT_FRJW(x)      (((uint32_t)(x) & 0x7u) << 16)
#define FLEXCAN_FDCBT_FPRESDIV(x)  (((uint32_t)(x) & 0x3FFu) << 20)

/* Message Buffer CS field layout */

#define MB_CS_DLC_SHIFT         16u
#define MB_CS_DLC_MASK          (0xFu << 16)
#define MB_CS_RTR               (1u << 20)
#define MB_CS_IDE               (1u << 21)
#define MB_CS_SRR               (1u << 22)
#define MB_CS_CODE_SHIFT        24u
#define MB_CS_CODE_MASK         (0xFu << 24)
#define MB_CS_ESI               (1u << 29)
#define MB_CS_BRS               (1u << 30)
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

/* MCXW727C MB RAM Geometry (512 bytes @ 0x080..0x27F) */

#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
#  define FLEXCAN_RXMB_COUNT    4u   /* MB0..1 Std RX, MB2..3 Ext RX */
#  define FLEXCAN_TXMB_COUNT    3u   /* MB4..6 TX (7 * 72 = 504 B <= 512 B) */
#  define FLEXCAN_MB_STRIDE     72u  /* 0x48: 8B header + 64B data (MBDSR0=3) */
#  define FLEXCAN_MB_DATA_WORDS 16u
#else
#  define FLEXCAN_RXMB_COUNT    8u   /* MB0..3 Std RX, MB4..7 Ext RX */
#  define FLEXCAN_TXMB_COUNT    8u   /* MB8..15 TX */
#  define FLEXCAN_MB_STRIDE     16u  /* 0x10: 8B header + 8B data */
#  define FLEXCAN_MB_DATA_WORDS 2u
#endif

#define FLEXCAN_TOTAL_MB        (FLEXCAN_RXMB_COUNT + FLEXCAN_TXMB_COUNT)
#define FLEXCAN_RTR_TIMEOUT_MS  500u /* Bounded RTR TX->RX MB ownership window */

#define FLEXCAN_RX_IFLAG_MASK   ((1u << FLEXCAN_RXMB_COUNT) - 1u)
#define FLEXCAN_TX_IFLAG_MASK   (((1u << FLEXCAN_TXMB_COUNT) - 1u) << FLEXCAN_RXMB_COUNT)

struct mcxw72_can_buf_s
{
#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
  struct canfd_frame frame;
#else
  struct can_frame   frame;
#endif
  uint8_t            extra[16]; /* Guard padding for optional SocketCAN cmsg */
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
#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
  struct canfd_frame      pending_tx;
  uint16_t                pending_len;
#else
  struct can_frame        pending_tx;
#endif
  clock_t                 rtr_deadline[FLEXCAN_TXMB_COUNT];
  uint16_t                arbi_bitrate;  /* Nominal bitrate in kbit/s */
  uint16_t                arbi_samplep;  /* Nominal sample point in % */
  uint8_t                 presdiv;
  uint8_t                 propseg;
  uint8_t                 pseg1;
  uint8_t                 pseg2;
  uint8_t                 rjw;
#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
  uint16_t                data_bitrate;  /* Data-phase bitrate in kbit/s */
  uint16_t                data_samplep;  /* Data-phase sample point in % */
  uint8_t                 fpresdiv;
  uint8_t                 fpropseg;
  uint8_t                 fpseg1;
  uint8_t                 fpseg2;
  uint8_t                 frjw;
  uint8_t                 tdcoff;
#endif
  uint32_t                forced_down_count;
  uint8_t                 rtr_pending_mask;
  bool                    pending_valid;
  bool                    bifup;
  bool                    loopback;
};

static struct mcxw72_can_s g_flexcan0;
static void flexcan_rtr_reap_work(void *arg);
static void flexcan_drain_tx(struct mcxw72_can_s *priv);

#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
static const uint8_t g_dlc_to_len[16] =
{
  0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u,
  8u, 12u, 16u, 20u, 24u, 32u, 48u, 64u
};

static int flexcan_len_to_dlc(uint8_t len)
{
  if (len <= 8u)
    {
      return (int)len;
    }

  switch (len)
    {
      case 12u: return 9;
      case 16u: return 10;
      case 20u: return 11;
      case 24u: return 12;
      case 32u: return 13;
      case 48u: return 14;
      case 64u: return 15;
      default:  return -EINVAL;
    }
}

/* Compute validated FlexCAN0 FDCBT data-phase timing from 48 MHz clock.
 * Supported data rates: 500, 1000, 2000 (default), 4000 kbit/s (>= arbi).
 * Remember: in NXP FDCBT, FPROPSEG is literal TQs (not +1); FPSEG1/2/RJW are +1. */

static int flexcan_calc_data_timing(uint16_t arbi_kbps,
                                    uint16_t data_kbps,
                                    uint16_t data_sp_pct,
                                    uint16_t *out_samplep,
                                    uint8_t *out_fpresdiv,
                                    uint8_t *out_fpropseg,
                                    uint8_t *out_fpseg1,
                                    uint8_t *out_fpseg2,
                                    uint8_t *out_frjw,
                                    uint8_t *out_tdcoff)
{
  uint8_t fpresdiv;
  uint8_t fpropseg;
  uint8_t fpseg1;
  uint8_t fpseg2;
  uint8_t frjw = 1u;
  uint32_t tdcoff;

  if (data_kbps < arbi_kbps)
    {
      return -EINVAL;
    }

  if (data_sp_pct != 0u && data_sp_pct != 75u)
    {
      return -EINVAL;
    }

  switch (data_kbps)
    {
      case 500u:
        /* 48 MHz / (6 * 16 TQ) = 500 kbps; 1 + 6 + 5 + 4 = 16 TQ (75.0%) */

        fpresdiv = 5u;
        fpropseg = 6u;
        fpseg1   = 4u;
        fpseg2   = 3u;
        break;
      case 1000u:
        /* 48 MHz / (3 * 16 TQ) = 1000 kbps; 1 + 6 + 5 + 4 = 16 TQ (75.0%) */

        fpresdiv = 2u;
        fpropseg = 6u;
        fpseg1   = 4u;
        fpseg2   = 3u;
        break;
      case 2000u:
        /* 48 MHz / (2 * 12 TQ) = 2000 kbps; 1 + 5 + 3 + 3 = 12 TQ (75.0%) */

        fpresdiv = 1u;
        fpropseg = 5u;
        fpseg1   = 2u;
        fpseg2   = 2u;
        break;
      case 4000u:
        /* 48 MHz / (1 * 12 TQ) = 4000 kbps; 1 + 5 + 3 + 3 = 12 TQ (75.0%) */

        fpresdiv = 0u;
        fpropseg = 5u;
        fpseg1   = 2u;
        fpseg2   = 2u;
        break;
      default:
        return -EINVAL;
    }

  /* Secondary Sample Point offset (clamped to 5-bit TDCOFF max 31) */

  tdcoff = ((uint32_t)fpropseg + (uint32_t)fpseg1 + 2u) *
           ((uint32_t)fpresdiv + 1u);
  if (tdcoff > 31u)
    {
      tdcoff = 31u;
    }

  *out_samplep  = 75u;
  *out_fpresdiv = fpresdiv;
  *out_fpropseg = fpropseg;
  *out_fpseg1   = fpseg1;
  *out_fpseg2   = fpseg2;
  *out_frjw     = frjw;
  *out_tdcoff   = (uint8_t)tdcoff;
  return OK;
}
#endif /* CONFIG_MCXW72_FLEXCAN0_CANFD */

/* Compute validated FlexCAN0 nominal timing from 48 MHz peripheral clock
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
  uint32_t w;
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

  /* Configure MCR: MAXMB, IRMQ = 1, FDEN (when CAN-FD), SRXDIS (!loopback) */

  uint32_t mcr = FLEXCAN_MCR_FRZ | FLEXCAN_MCR_HALT |
                 FLEXCAN_MCR_SUPV | FLEXCAN_MCR_IRMQ |
                 FLEXCAN_MCR_MAXMB(FLEXCAN_TOTAL_MB - 1u);
#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
  mcr |= FLEXCAN_MCR_FDEN;
#endif
  if (!priv->loopback)
    {
      mcr |= FLEXCAN_MCR_SRXDIS;
    }
  putreg32(mcr, base + FLEXCAN_MCR_OFF);

  /* Program CTRL1 (CLKSRC + LPB + Classic timing) and CTRL2 */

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

  uint32_t ctrl2 = FLEXCAN_CTRL2_EACEN | FLEXCAN_CTRL2_RRS;
#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
  ctrl2 |= FLEXCAN_CTRL2_ISOCANFDEN;
#endif
  putreg32(ctrl2, base + FLEXCAN_CTRL2_OFF);

#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
  /* Program CBT (extended nominal timing) + FDCTRL (64B MBDSR0=3, BRS, TDC)
   * + FDCBT (fast data-phase timing). Per NXP FlexCAN RM, TDC must be
   * disabled in internal loopback mode (LPB=1). */

  uint32_t cbt = FLEXCAN_CBT_BTF |
                 FLEXCAN_CBT_EPRESDIV(priv->presdiv) |
                 FLEXCAN_CBT_ERJW(priv->rjw) |
                 FLEXCAN_CBT_EPROPSEG(priv->propseg) |
                 FLEXCAN_CBT_EPSEG1(priv->pseg1) |
                 FLEXCAN_CBT_EPSEG2(priv->pseg2);
  putreg32(cbt, base + FLEXCAN_CBT_OFF);

  uint32_t fdctrl = FLEXCAN_FDCTRL_FDRATE | FLEXCAN_FDCTRL_MBDSR0(3u);
  if (!priv->loopback && priv->data_bitrate >= 1000u)
    {
      fdctrl |= FLEXCAN_FDCTRL_TDCEN | FLEXCAN_FDCTRL_TDCOFF(priv->tdcoff);
    }
  putreg32(fdctrl, base + FLEXCAN_FDCTRL_OFF);

  uint32_t fdcbt = FLEXCAN_FDCBT_FPRESDIV(priv->fpresdiv) |
                   FLEXCAN_FDCBT_FRJW(priv->frjw) |
                   FLEXCAN_FDCBT_FPROPSEG(priv->fpropseg) |
                   FLEXCAN_FDCBT_FPSEG1(priv->fpseg1) |
                   FLEXCAN_FDCBT_FPSEG2(priv->fpseg2);
  putreg32(fdcbt, base + FLEXCAN_FDCBT_OFF);
#endif

  /* Accept all IDs (promiscuous RX masks; SocketCAN filters in upper layer) */

  putreg32(0u, base + FLEXCAN_RXMGMASK_OFF);
  putreg32(0u, base + FLEXCAN_RX14MASK_OFF);
  putreg32(0u, base + FLEXCAN_RX15MASK_OFF);

  for (i = 0u; i < FLEXCAN_TOTAL_MB; i++)
    {
      uintptr_t mb = flexcan_mb_addr(base, i);
      /* Promiscuous individual masks on dedicated RX MBs; exact 29-bit ID
       * masks on TX MBs so RTR-switched RX_EMPTY mailboxes match only the
       * requested remote ID on real silicon (IRMQ = 1). */

      putreg32(i < FLEXCAN_RXMB_COUNT ? 0u : MB_ID_EXT_MASK,
               base + FLEXCAN_RXIMR_OFF(i));
      putreg32(0u, mb + 4u);
      for (w = 0u; w < FLEXCAN_MB_DATA_WORDS; w++)
        {
          putreg32(0u, mb + 8u + (w * 4u));
        }

      if (i < FLEXCAN_RXMB_COUNT)
        {
          /* First half of RX MBs for Std ID, second half for Ext ID */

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
          continue;
        }

      if (code == MB_CODE_RX_EMPTY &&
          (sclock_t)(now - priv->rtr_deadline[idx]) >= 0)
        {
          bool mb_reclaimed = false;
          irqstate_t flags = up_irq_save();
          uint32_t cur_code = (getreg32(mb + 0u) & MB_CS_CODE_MASK) >>
                              MB_CS_CODE_SHIFT;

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

static int flexcan_transmit_raw(struct mcxw72_can_s *priv,
                                const void *buf, uint16_t buflen)
{
  int mbi;
  uintptr_t mb;
  canid_t can_id;
  const uint8_t *data;
  uint8_t dlen;
  uint8_t fd_flags = 0u;
  bool is_fd = false;
  int dlc;
  uint32_t cs;
  uint32_t id;
  uint32_t nwords;
  uint32_t w;

  if (buf == NULL)
    {
      NETDEV_TXERRORS(&priv->dev);
      return -EINVAL;
    }

  if (buflen == sizeof(struct can_frame))
    {
      const struct can_frame *cf = (const struct can_frame *)buf;
      if (cf->can_dlc > CAN_MAX_DLEN)
        {
          syslog(LOG_ERR,
                 "ERROR: FlexCAN0 invalid Classic CAN DLC %u (max %u)\n",
                 cf->can_dlc, CAN_MAX_DLEN);
          NETDEV_TXERRORS(&priv->dev);
          return -EINVAL;
        }

      can_id = cf->can_id;
      dlen   = cf->can_dlc;
      dlc    = (int)dlen;
      data   = cf->data;
      is_fd  = false;
    }
#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
  else if (buflen == sizeof(struct canfd_frame))
    {
      const struct canfd_frame *fdf = (const struct canfd_frame *)buf;

      /* ISO 11898-1: Remote Transmission Request is forbidden in CAN-FD */

      if ((fdf->can_id & CAN_RTR_FLAG) != 0u)
        {
          syslog(LOG_ERR,
                 "ERROR: FlexCAN0 rejected illegal CAN-FD RTR frame id=0x%lx\n",
                 (unsigned long)fdf->can_id);
          NETDEV_TXERRORS(&priv->dev);
          return -EINVAL;
        }

      dlc = flexcan_len_to_dlc(fdf->len);
      if (dlc < 0)
        {
          syslog(LOG_ERR,
                 "ERROR: FlexCAN0 invalid non-discrete CAN-FD len %u\n",
                 fdf->len);
          NETDEV_TXERRORS(&priv->dev);
          return -EINVAL;
        }

      can_id   = fdf->can_id;
      dlen     = fdf->len;
      fd_flags = fdf->flags;
      data     = fdf->data;
      is_fd    = true;
    }
#endif
  else
    {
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

  cs = (MB_CODE_TX_DATA << MB_CS_CODE_SHIFT) |
       (((uint32_t)dlc << MB_CS_DLC_SHIFT) & MB_CS_DLC_MASK);

  if (is_fd)
    {
      cs |= MB_CS_EDL;
      if ((fd_flags & CANFD_BRS) != 0u)
        {
          cs |= MB_CS_BRS;
        }
      if ((fd_flags & CANFD_ESI) != 0u)
        {
          cs |= MB_CS_ESI;
        }
    }

  if ((can_id & CAN_EFF_FLAG) != 0u)
    {
      cs |= MB_CS_IDE | MB_CS_SRR;
      id  = can_id & MB_ID_EXT_MASK;
    }
  else
    {
      id  = (can_id & MB_ID_STD_MASK) << MB_ID_STD_SHIFT;
    }

  if (!is_fd && (can_id & CAN_RTR_FLAG) != 0u)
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

  putreg32(id, mb + 4u);

  nwords = ((uint32_t)dlen + 3u) / 4u;
  if (nwords < 2u)
    {
      nwords = 2u;
    }

  for (w = 0u; w < nwords; w++)
    {
      uint32_t b0 = ((w * 4u + 0u) < dlen) ? data[w * 4u + 0u] : 0u;
      uint32_t b1 = ((w * 4u + 1u) < dlen) ? data[w * 4u + 1u] : 0u;
      uint32_t b2 = ((w * 4u + 2u) < dlen) ? data[w * 4u + 2u] : 0u;
      uint32_t b3 = ((w * 4u + 3u) < dlen) ? data[w * 4u + 3u] : 0u;
      uint32_t word = (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
      putreg32(word, mb + 8u + (w * 4u));
    }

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

  if (dev->d_buf == NULL)
    {
      NETDEV_TXERRORS(&priv->dev);
      return 1;
    }

  ret = flexcan_transmit_raw(priv, dev->d_buf, dev->d_len);
  if (ret == -EBUSY)
    {
      /* Defensive preservation: never silently drop an accepted frame */

      size_t copy_len = dev->d_len;
      if (copy_len > sizeof(priv->pending_tx))
        {
          copy_len = sizeof(priv->pending_tx);
        }

      memcpy(&priv->pending_tx, dev->d_buf, copy_len);
#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
      priv->pending_len   = (uint16_t)copy_len;
#endif
      priv->pending_valid = true;
      return 1;
    }

  if (ret < 0)
    {
      return 1;
    }

  /* Stop polling immediately if all TX mailboxes are now occupied so NuttX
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
#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
      uint16_t plen = priv->pending_len;
#else
      uint16_t plen = sizeof(struct can_frame);
#endif
      if (flexcan_find_free_txmb(priv) >= 0 &&
          flexcan_transmit_raw(priv, &priv->pending_tx, plen) == OK)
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

static void flexcan_read_mb_words(uintptr_t mb, uint32_t *words, uint32_t nwords)
{
  uint32_t w;

  for (w = 0u; w < nwords; w++)
    {
      words[w] = getreg32(mb + 8u + (w * 4u));
    }
}

static void flexcan_deliver_rx(struct mcxw72_can_s *priv, uint32_t cs,
                               uint32_t id, const uint32_t *words)
{
  canid_t can_id;
  uint8_t dlc = (uint8_t)((cs & MB_CS_DLC_MASK) >> MB_CS_DLC_SHIFT);
  uint32_t w;

  if ((cs & MB_CS_IDE) != 0u)
    {
      can_id = (id & MB_ID_EXT_MASK) | CAN_EFF_FLAG;
    }
  else
    {
      can_id = (id >> MB_ID_STD_SHIFT) & MB_ID_STD_MASK;
    }

#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
  if ((cs & MB_CS_EDL) != 0u)
    {
      struct canfd_frame *fdf = &priv->rxbuf.frame;
      uint8_t dlen = g_dlc_to_len[dlc & 0xFu];
      uint32_t nwords = ((uint32_t)dlen + 3u) / 4u;

      memset(fdf, 0, sizeof(*fdf));
      fdf->can_id = can_id;
      fdf->len    = dlen;
      fdf->flags  = CANFD_FDF;
      if ((cs & MB_CS_BRS) != 0u)
        {
          fdf->flags |= CANFD_BRS;
        }
      if ((cs & MB_CS_ESI) != 0u)
        {
          fdf->flags |= CANFD_ESI;
        }

      for (w = 0u; w < nwords; w++)
        {
          uint32_t word = words[w];
          if (w * 4u + 0u < dlen) fdf->data[w * 4u + 0u] = (uint8_t)((word >> 24) & 0xFFu);
          if (w * 4u + 1u < dlen) fdf->data[w * 4u + 1u] = (uint8_t)((word >> 16) & 0xFFu);
          if (w * 4u + 2u < dlen) fdf->data[w * 4u + 2u] = (uint8_t)((word >> 8)  & 0xFFu);
          if (w * 4u + 3u < dlen) fdf->data[w * 4u + 3u] = (uint8_t)(word & 0xFFu);
        }

      priv->dev.d_buf = (uint8_t *)fdf;
      priv->dev.d_len = sizeof(struct canfd_frame);
      NETDEV_RXPACKETS(&priv->dev);
      can_input(&priv->dev);
      priv->dev.d_buf = (uint8_t *)&priv->txbuf.frame;
      priv->dev.d_len = 0;
      return;
    }
#endif /* CONFIG_MCXW72_FLEXCAN0_CANFD */

  /* Classic CAN frame (works in both Classic and CAN-FD coexistence modes) */

  {
    struct can_frame *frame = (struct can_frame *)&priv->rxbuf.frame;
    memset(frame, 0, sizeof(*frame));
    if ((cs & MB_CS_RTR) != 0u)
      {
        can_id |= CAN_RTR_FLAG;
      }

    if (dlc > CAN_MAX_DLEN)
      {
        dlc = CAN_MAX_DLEN;
      }

    frame->can_id  = can_id;
    frame->can_dlc = dlc;
    for (w = 0u; w < 2u; w++)
      {
        uint32_t word = words[w];
        frame->data[w * 4u + 0u] = (uint8_t)((word >> 24) & 0xFFu);
        frame->data[w * 4u + 1u] = (uint8_t)((word >> 16) & 0xFFu);
        frame->data[w * 4u + 2u] = (uint8_t)((word >> 8)  & 0xFFu);
        frame->data[w * 4u + 3u] = (uint8_t)(word & 0xFFu);
      }

    priv->dev.d_buf = (uint8_t *)frame;
    priv->dev.d_len = sizeof(struct can_frame);
    NETDEV_RXPACKETS(&priv->dev);
    can_input(&priv->dev);
    priv->dev.d_buf = (uint8_t *)&priv->txbuf.frame;
    priv->dev.d_len = 0;
  }
}

static void flexcan_irq_work(void *arg)
{
  struct mcxw72_can_s *priv = (struct mcxw72_can_s *)arg;
  uint32_t all_mask = FLEXCAN_RX_IFLAG_MASK | FLEXCAN_TX_IFLAG_MASK;
  uint32_t words[FLEXCAN_MB_DATA_WORDS];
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

      /* 1. Reap TX completion / RTR-switch events FIRST and drain TX */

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
              continue;
            }

          putreg32(1u << mbi, priv->base + FLEXCAN_IFLAG1_OFF);
          if (code == MB_CODE_TX_INACTIVE)
            {
              pass_tx_freed = true;
            }
        }

      if (pass_tx_freed)
        {
          flexcan_drain_tx(priv);
        }

      /* 2. Drain dedicated RX mailboxes */

      for (mbi = 0u; mbi < FLEXCAN_RXMB_COUNT; mbi++)
        {
          if ((flags & (1u << mbi)) == 0u)
            {
              continue;
            }

          uintptr_t mb = flexcan_mb_addr(priv->base, mbi);
          uint32_t cs  = getreg32(mb + 0u);
          uint32_t id  = getreg32(mb + 4u);
          flexcan_read_mb_words(mb, words, FLEXCAN_MB_DATA_WORDS);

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

          flexcan_deliver_rx(priv, cs, id, words);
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
              flexcan_read_mb_words(mb, words, FLEXCAN_MB_DATA_WORDS);

              (void)getreg32(priv->base + FLEXCAN_TIMER_OFF);
              putreg32(1u << mbi, priv->base + FLEXCAN_IFLAG1_OFF);
              putreg32(MB_CODE_TX_INACTIVE << MB_CS_CODE_SHIFT, mb + 0u);
              priv->rtr_pending_mask &= (uint8_t)~(1u << (mbi - FLEXCAN_RXMB_COUNT));

              flexcan_deliver_rx(priv, cs, id, words);
              tx_freed = true;
            }
        }
    }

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

  flags = up_irq_save();
  up_disable_irq(priv->irq);
  putreg32(0u, priv->base + FLEXCAN_IMASK1_OFF);
  up_irq_restore(flags);

  ret = flexcan_enter_freeze(priv->base);
  if (ret < 0)
    {
      int rb_ret;

      syslog(LOG_ERR,
             "ERROR: FlexCAN0 enter freeze on ifdown failed: %d (rolling back)\n",
             ret);
      rb_ret = flexcan_exit_freeze(priv->base);
      if (rb_ret < 0)
        {
          syslog(LOG_ERR,
                 "ERROR: FlexCAN0 ifdown rollback exit-freeze failed: %d "
                 "(controller stuck; forcing interface DOWN)\n",
                 rb_ret);
          flexcan_finalize_down(priv);
          priv->forced_down_count++;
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

  flexcan_finalize_down(priv);
  return OK;
}

static int flexcan_txavail(struct net_driver_s *dev)
{
  struct mcxw72_can_s *priv = (struct mcxw72_can_s *)dev->d_private;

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
#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
          req->data_bitrate = priv->data_bitrate;
          req->data_samplep = priv->data_samplep;
#else
          req->data_bitrate = 0u;
          req->data_samplep = 0u;
#endif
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
#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
          uint16_t eff_data_kbps;
          uint16_t eff_data_sp;
          uint16_t norm_data_sp;
          uint8_t fpresdiv;
          uint8_t fpropseg;
          uint8_t fpseg1;
          uint8_t fpseg2;
          uint8_t frjw;
          uint8_t tdcoff;
#endif

          if (req == NULL)
            {
              return -EINVAL;
            }

          if (priv->bifup || (dev->d_flags & IFF_UP) != 0u)
            {
              return -EBUSY;
            }

#ifndef CONFIG_MCXW72_FLEXCAN0_CANFD
          if (req->data_bitrate != 0u || req->data_samplep != 0u)
            {
              return -EINVAL;
            }
#endif

          ret = flexcan_calc_nominal_timing(req->arbi_bitrate,
                                            req->arbi_samplep,
                                            &norm_sp, &presdiv,
                                            &propseg, &pseg1,
                                            &pseg2, &rjw);
          if (ret < 0)
            {
              return ret;
            }

#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
          eff_data_kbps = (req->data_bitrate != 0u)
                          ? req->data_bitrate
                          : priv->data_bitrate;
          eff_data_sp   = (req->data_bitrate != 0u)
                          ? req->data_samplep
                          : priv->data_samplep;
          ret = flexcan_calc_data_timing(req->arbi_bitrate,
                                         eff_data_kbps, eff_data_sp,
                                         &norm_data_sp, &fpresdiv,
                                         &fpropseg, &fpseg1,
                                         &fpseg2, &frjw, &tdcoff);
          if (ret < 0)
            {
              return ret;
            }

          priv->data_bitrate = eff_data_kbps;
          priv->data_samplep = norm_data_sp;
          priv->fpresdiv     = fpresdiv;
          priv->fpropseg     = fpropseg;
          priv->fpseg1       = fpseg1;
          priv->fpseg2       = fpseg2;
          priv->frjw         = frjw;
          priv->tdcoff       = tdcoff;
#endif

          priv->arbi_bitrate = req->arbi_bitrate;
          priv->arbi_samplep = norm_sp;
          priv->presdiv      = presdiv;
          priv->propseg      = propseg;
          priv->pseg1        = pseg1;
          priv->pseg2        = pseg2;
          priv->rjw          = rjw;
          ret = OK;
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

int mcxw72_flexcan_set_loopback(int intf, bool enable)
{
  struct mcxw72_can_s *priv = &g_flexcan0;
  int ret = OK;

  if (intf != 0)
    {
      return -EINVAL;
    }

  net_lock();
  if (priv->bifup || (priv->dev.d_flags & IFF_UP) != 0u)
    {
      ret = -EBUSY;
    }
  else
    {
      priv->loopback = enable;
    }
  net_unlock();
  return ret;
}

bool mcxw72_flexcan_get_loopback(int intf)
{
  if (intf != 0)
    {
      return false;
    }

  return g_flexcan0.loopback;
}

uint32_t mcxw72_flexcan_get_forced_down_count(int intf)
{
  if (intf != 0)
    {
      return 0u;
    }

  return g_flexcan0.forced_down_count;
}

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
#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
  priv->data_bitrate = 2000u;
  priv->data_samplep = 75u;
  priv->fpresdiv     = 1u;
  priv->fpropseg     = 5u;
  priv->fpseg1       = 2u;
  priv->fpseg2       = 2u;
  priv->frjw         = 1u;
  priv->tdcoff       = 18u; /* (5 + 2 + 2) * (1 + 1) = 18 */
#endif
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
