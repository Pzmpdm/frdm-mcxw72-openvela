/****************************************************************************
 * vendor/nxp/boards/mcxw72/frdm-mcxw72/src/mcxw72_canctl.c
 *
 * Out-of-tree NSH utility `canctl` for SocketCAN bitrate ioctl
 * (SIOCGCANBITRATE / SIOCSCANBITRATE) and poll() DOWN-notification testing.
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <nuttx/can.h>
#include <nuttx/net/ioctl.h>

static void print_usage(void)
{
  printf("Usage:\n");
  printf("  canctl get [ifname]\n");
  printf("  canctl set <kbps> [samplep] [ifname]\n");
  printf("  canctl pollwait <timeout_ms> [ifname]\n");
}

static int open_can_socket(const char *ifname, bool do_bind)
{
  int s;
  struct sockaddr_can addr;

  s = socket(PF_CAN, SOCK_RAW, CAN_RAW);
  if (s < 0)
    {
      printf("canctl socket ERROR: errno=%d\n", errno);
      return -1;
    }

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
      int s = open_can_socket(ifname, false);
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

      unsigned long kbps = strtoul(argv[2], NULL, 10);
      unsigned long sp = (argc >= 4) ? strtoul(argv[3], NULL, 10) : 75ul;
      const char *ifname = (argc >= 5) ? argv[4] : "can0";
      struct ifreq ifr;
      int s = open_can_socket(ifname, false);
      if (s < 0)
        {
          return 1;
        }

      memset(&ifr, 0, sizeof(ifr));
      strlcpy(ifr.ifr_name, ifname, IFNAMSIZ);
      ifr.ifr_ifru.ifru_can_data.arbi_bitrate = (uint16_t)kbps;
      ifr.ifr_ifru.ifru_can_data.arbi_samplep = (uint16_t)sp;
      ifr.ifr_ifru.ifru_can_data.data_bitrate = 0u;
      ifr.ifr_ifru.ifru_can_data.data_samplep = 0u;

      if (ioctl(s, SIOCSCANBITRATE, &ifr) < 0)
        {
          printf("canctl set ERROR: errno=%d\n", errno);
          close(s);
          return 1;
        }

      printf("canctl set OK: %s bitrate=%lu samplep=%lu\n", ifname, kbps, sp);
      close(s);
      return 0;
    }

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
      int s = open_can_socket(ifname, true);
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
