/****************************************************************************
 * vendor/nxp/boards/mcxw72/frdm-mcxw72/src/mcxw72_canctl.c
 *
 * Out-of-tree NSH utility `canctl` for SocketCAN bitrate ioctl
 * (SIOCGCANBITRATE / SIOCSCANBITRATE), poll() DOWN-notification testing,
 * hardware loopback control, and CAN-FD end-to-end verification.
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <nuttx/can.h>
#include <nuttx/net/ioctl.h>

#include "mcxw72_flexcan.h"

static bool parse_u16_strict(const char *s, uint16_t *out)
{
  const char *p;
  char *end = NULL;
  unsigned long val;

  if (s == NULL || s[0] == '\0')
    {
      return false;
    }

  /* Reject leading whitespace, signs, or any non-ASCII decimal digit (R2-m-01) */

  for (p = s; *p != '\0'; p++)
    {
      if (*p < '0' || *p > '9')
        {
          return false;
        }
    }

  errno = 0;
  val = strtoul(s, &end, 10);
  if (errno != 0 || end == s || *end != '\0' || val > 0xFFFFul)
    {
      return false;
    }

  *out = (uint16_t)val;
  return true;
}

static void print_usage(void)
{
  printf("Usage:\n");
  printf("  canctl get [ifname]\n");
  printf("  canctl set <kbps> [samplep] [data_kbps] [data_samplep] [ifname]\n");
  printf("  canctl pollwait <timeout_ms> [ifname]\n");
  printf("  canctl loopback [0|1]\n");
  printf("  canctl fdowncount\n");
#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
  printf("  canctl fdtest <peer|loopback> [ifname]\n");
#endif
}

static int open_can_socket(const char *ifname, bool do_bind, bool enable_fd)
{
  int s;
  struct sockaddr_can addr;

  s = socket(PF_CAN, SOCK_RAW, CAN_RAW);
  if (s < 0)
    {
      printf("canctl socket ERROR: errno=%d\n", errno);
      return -1;
    }

#ifdef CONFIG_NET_CAN_CANFD
  if (enable_fd)
    {
      int on = 1;
      if (setsockopt(s, SOL_CAN_RAW, CAN_RAW_FD_FRAMES, &on, sizeof(on)) < 0)
        {
          printf("canctl setsockopt(CAN_RAW_FD_FRAMES) ERROR: errno=%d\n", errno);
          close(s);
          return -1;
        }
    }
#else
  (void)enable_fd;
#endif

  if (do_bind)
    {
      memset(&addr, 0, sizeof(addr));
      addr.can_family  = AF_CAN;
      addr.can_ifindex = if_nametoindex(ifname);
      if (addr.can_ifindex == 0)
        {
          printf("canctl if_nametoindex(%s) ERROR: errno=%d\n", ifname, errno);
          close(s);
          return -1;
        }

      if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) < 0)
        {
          printf("canctl bind(%s) ERROR: errno=%d\n", ifname, errno);
          close(s);
          return -1;
        }
    }

  return s;
}

#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
static int recv_with_timeout(int s, void *buf, size_t maxlen, int timeout_ms)
{
  struct pollfd pfd;
  int ret;

  pfd.fd      = s;
  pfd.events  = POLLIN;
  pfd.revents = 0;
  ret = poll(&pfd, 1, timeout_ms);
  if (ret <= 0)
    {
      return ret;
    }

  return (int)read(s, buf, maxlen);
}

static int run_fdtest(const char *mode, const char *ifname)
{
  static const uint8_t legal_lens[16] =
  {
    0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u,
    8u, 12u, 16u, 20u, 24u, 32u, 48u, 64u
  };
  bool is_peer = (strcmp(mode, "peer") == 0);
  uint32_t id_delta = is_peer ? 1u : 0u;
  int s;
  int failed = 0;
  size_t i;

  s = open_can_socket(ifname, true, true);
  if (s < 0)
    {
      return 1;
    }

  /* 1. All 16 legal ISO CAN-FD lengths: alternating Std/Ext and BRS on/off */

  for (i = 0; i < sizeof(legal_lens); i++)
    {
      struct canfd_frame tx;
      struct canfd_frame rx;
      uint8_t len = legal_lens[i];
      bool ext = ((i & 1u) != 0u);
      bool brs = ((i & 2u) == 0u) || (len == 64u);
      uint32_t base_id = ext ? (0x12340000u + (uint32_t)(i * 2u))
                             : (0x200u + (uint32_t)(i * 2u));
      uint32_t exp_id = (base_id + id_delta) | (ext ? CAN_EFF_FLAG : 0u);
      int n;
      uint8_t b;

      memset(&tx, 0, sizeof(tx));
      tx.can_id = base_id | (ext ? CAN_EFF_FLAG : 0u);
      tx.len    = len;
      tx.flags  = CANFD_FDF | (brs ? CANFD_BRS : 0u);
      for (b = 0; b < len; b++)
        {
          tx.data[b] = (uint8_t)((i * 17u + b * 3u + 0xA5u) & 0xFFu);
        }

      n = (int)write(s, &tx, CANFD_MTU);
      if (n != (int)CANFD_MTU)
        {
          printf("fdtest FAIL len=%u write=%d errno=%d\n", len, n, errno);
          failed++;
          continue;
        }

      memset(&rx, 0, sizeof(rx));
      n = recv_with_timeout(s, &rx, sizeof(rx), 400);
      if (n != (int)CANFD_MTU)
        {
          printf("fdtest FAIL len=%u read=%d\n", len, n);
          failed++;
          continue;
        }

      bool brs_ok = (((rx.flags & CANFD_BRS) != 0u) == brs);
      bool data_ok = (rx.len == len) && (memcmp(rx.data, tx.data, len) == 0);
      if (rx.can_id != exp_id || !brs_ok || !data_ok)
        {
          printf("fdtest FAIL len=%u id=0x%lx(exp 0x%lx) rxlen=%u flags=0x%02x brs=%d\n",
                 len, (unsigned long)rx.can_id, (unsigned long)exp_id,
                 rx.len, rx.flags, brs ? 1 : 0);
          failed++;
        }
    }

  printf("fdtest ALL16_LENGTHS failed=%d\n", failed);

  /* 2. Classic CAN coexistence on FD-enabled controller */

  {
    struct can_frame cf_tx;
    struct can_frame cf_rx;
    int n;

    memset(&cf_tx, 0, sizeof(cf_tx));
    cf_tx.can_id  = 0x350u;
    cf_tx.can_dlc = 4u;
    cf_tx.data[0] = 0xCAu;
    cf_tx.data[1] = 0xFEu;
    cf_tx.data[2] = 0x12u;
    cf_tx.data[3] = 0x34u;

    n = (int)write(s, &cf_tx, CAN_MTU);
    if (n != (int)CAN_MTU)
      {
        printf("fdtest CLASSIC_COEX FAIL write=%d errno=%d\n", n, errno);
        failed++;
      }
    else
      {
        memset(&cf_rx, 0, sizeof(cf_rx));
        n = recv_with_timeout(s, &cf_rx, sizeof(cf_rx), 400);
        if (n == (int)CAN_MTU &&
            cf_rx.can_id == (0x350u + id_delta) &&
            cf_rx.can_dlc == 4u &&
            memcmp(cf_rx.data, cf_tx.data, 4u) == 0)
          {
            printf("fdtest CLASSIC_COEX OK id=0x%lx\n", (unsigned long)cf_rx.can_id);
          }
        else
          {
            printf("fdtest CLASSIC_COEX FAIL read=%d id=0x%lx dlc=%u\n",
                   n, (unsigned long)cf_rx.can_id, cf_rx.can_dlc);
            failed++;
          }
      }
  }

  /* 3. Negative control: illegal CAN-FD RTR frame must NOT be transmitted/received */

  {
    struct canfd_frame bad;
    struct canfd_frame rx;
    int n;

    memset(&bad, 0, sizeof(bad));
    bad.can_id = 0x360u | CAN_RTR_FLAG;
    bad.len    = 8u;
    bad.flags  = CANFD_FDF | CANFD_BRS;
    (void)write(s, &bad, CANFD_MTU);
    n = recv_with_timeout(s, &rx, sizeof(rx), 150);
    if (n == 0)
      {
        printf("fdtest FD_RTR_REJECT OK (no frame escaped)\n");
      }
    else
      {
        printf("fdtest FD_RTR_REJECT FAIL unexpected rx=%d id=0x%lx\n",
               n, (unsigned long)rx.can_id);
        failed++;
      }
  }

  close(s);
  printf("fdtest SUMMARY mode=%s failed=%d\n", mode, failed);
  return (failed == 0) ? 0 : 1;
}
#endif /* CONFIG_MCXW72_FLEXCAN0_CANFD */

int main(int argc, char *argv[])
{
  if (argc < 2)
    {
      print_usage();
      return 1;
    }

  if (strcmp(argv[1], "get") == 0)
    {
      const char *ifname = (argc >= 3) ? argv[2] : "can0";
      struct ifreq ifr;
      int s = open_can_socket(ifname, false, false);
      if (s < 0)
        {
          return 1;
        }

      memset(&ifr, 0, sizeof(ifr));
      strlcpy(ifr.ifr_name, ifname, IFNAMSIZ);
      if (ioctl(s, SIOCGCANBITRATE, &ifr) < 0)
        {
          printf("canctl get ERROR: errno=%d\n", errno);
          close(s);
          return 1;
        }

      printf("%s bitrate=%u samplep=%u data_bitrate=%u data_samplep=%u\n",
             ifname,
             ifr.ifr_ifru.ifru_can_data.arbi_bitrate,
             ifr.ifr_ifru.ifru_can_data.arbi_samplep,
             ifr.ifr_ifru.ifru_can_data.data_bitrate,
             ifr.ifr_ifru.ifru_can_data.data_samplep);
      close(s);
      return 0;
    }

  if (strcmp(argv[1], "set") == 0)
    {
      if (argc < 3)
        {
          print_usage();
          return 1;
        }

      uint16_t kbps = 0u;
      uint16_t sp = 75u;
      uint16_t data_kbps = 0u;
      uint16_t data_sp = 0u;
      const char *ifname = "can0";
      struct ifreq ifr;
      int s;

      if (!parse_u16_strict(argv[2], &kbps))
        {
          printf("canctl set ERROR: errno=%d (invalid bitrate '%s')\n",
                 EINVAL, argv[2]);
          return 1;
        }

      if (argc >= 4)
        {
          if (!parse_u16_strict(argv[3], &sp))
            {
              printf("canctl set ERROR: errno=%d (invalid samplep '%s')\n",
                     EINVAL, argv[3]);
              return 1;
            }
        }

      if (argc >= 5)
        {
          if (parse_u16_strict(argv[4], &data_kbps))
            {
              if (argc >= 6)
                {
                  if (parse_u16_strict(argv[5], &data_sp))
                    {
                      if (argc >= 7)
                        {
                          ifname = argv[6];
                        }
                    }
                  else if (argv[5][0] >= '0' && argv[5][0] <= '9')
                    {
                      printf("canctl set ERROR: errno=%d (invalid data_samplep '%s')\n",
                             EINVAL, argv[5]);
                      return 1;
                    }
                  else
                    {
                      ifname = argv[5];
                    }
                }
            }
          else if (argv[4][0] >= '0' && argv[4][0] <= '9')
            {
              printf("canctl set ERROR: errno=%d (invalid data_bitrate '%s')\n",
                     EINVAL, argv[4]);
              return 1;
            }
          else
            {
              ifname = argv[4];
            }
        }

      s = open_can_socket(ifname, false, false);
      if (s < 0)
        {
          return 1;
        }

      memset(&ifr, 0, sizeof(ifr));
      strlcpy(ifr.ifr_name, ifname, IFNAMSIZ);
      ifr.ifr_ifru.ifru_can_data.arbi_bitrate = kbps;
      ifr.ifr_ifru.ifru_can_data.arbi_samplep = sp;
      ifr.ifr_ifru.ifru_can_data.data_bitrate = data_kbps;
      ifr.ifr_ifru.ifru_can_data.data_samplep = data_sp;

      if (ioctl(s, SIOCSCANBITRATE, &ifr) < 0)
        {
          printf("canctl set ERROR: errno=%d\n", errno);
          close(s);
          return 1;
        }

      printf("canctl set OK: %s bitrate=%u samplep=%u data_bitrate=%u data_samplep=%u\n",
             ifname, kbps, sp, data_kbps, data_sp);
      close(s);
      return 0;
    }

  if (strcmp(argv[1], "fdowncount") == 0)
    {
      printf("can0 forced_down_count=%lu\n",
             (unsigned long)mcxw72_flexcan_get_forced_down_count(0));
      return 0;
    }

  if (strcmp(argv[1], "loopback") == 0)
    {
      if (argc < 3)
        {
          printf("can0 loopback=%d\n", mcxw72_flexcan_get_loopback(0) ? 1 : 0);
          return 0;
        }

      bool enable = (atoi(argv[2]) != 0);
      int ret = mcxw72_flexcan_set_loopback(0, enable);
      if (ret < 0)
        {
          printf("canctl loopback ERROR: errno=%d\n", -ret);
          return 1;
        }

      printf("canctl loopback OK: can0 loopback=%d\n", enable ? 1 : 0);
      return 0;
    }

#ifdef CONFIG_MCXW72_FLEXCAN0_CANFD
  if (strcmp(argv[1], "fdtest") == 0)
    {
      const char *mode = (argc >= 3) ? argv[2] : "peer";
      const char *ifname = (argc >= 4) ? argv[3] : "can0";
      return run_fdtest(mode, ifname);
    }
#endif

  if (strcmp(argv[1], "pollwait") == 0)
    {
      if (argc < 3)
        {
          print_usage();
          return 1;
        }

      int timeout_ms = atoi(argv[2]);
      const char *ifname = (argc >= 4) ? argv[3] : "can0";
      struct pollfd pfd;
      int s = open_can_socket(ifname, true, false);
      int ret;

      if (s < 0)
        {
          return 1;
        }

      memset(&pfd, 0, sizeof(pfd));
      pfd.fd     = s;
      pfd.events = POLLIN;

      printf("canctl pollwait READY %s timeout=%d\n", ifname, timeout_ms);
      fflush(stdout);

      ret = poll(&pfd, 1, timeout_ms);
      printf("canctl pollwait DONE ret=%d revents=0x%04x errno=%d\n",
             ret, (unsigned int)pfd.revents, (ret < 0) ? errno : 0);
      close(s);
      return (ret >= 0) ? 0 : 1;
    }

  print_usage();
  return 1;
}
