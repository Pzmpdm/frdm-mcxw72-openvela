/****************************************************************************
 * vendor/nxp/boards/mcxw72/frdm-mcxw72/src/mcxw72_p5ctl.c
 *
 * Out-of-tree NSH utility `p5ctl` for Phase 5 peripherals:
 *   p5ctl rtc get | set <epoch> | alarm <rel_sec>
 *   p5ctl crc test
 *   p5ctl uart1 <peer|loopback>
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>

#ifdef CONFIG_MCXW72_RTC
#  include <nuttx/timers/rtc.h>
#endif
#ifdef CONFIG_MCXW72_CRC0
#  include "mcxw72_crc.h"
#endif
#ifdef CONFIG_MCXW72_LPUART0
#  include "mcxw72_serial.h"
#endif

static bool parse_strict_u32(const char *s, uint32_t *out)
{
  uint64_t val = 0u;
  const char *p = s;

  if (s == NULL || *s == '\0')
    {
      return false;
    }

  while (*p != '\0')
    {
      if (*p < '0' || *p > '9')
        {
          return false;
        }

      val = val * 10ull + (uint64_t)(*p - '0');
      if (val > 0xFFFFFFFFull)
        {
          return false;
        }

      p++;
    }

  *out = (uint32_t)val;
  return true;
}

static void print_usage(void)
{
  printf("Usage:\n");
  printf("  p5ctl rtc get | set <epoch_secs> | alarm <rel_secs>\n");
  printf("  p5ctl crc test\n");
  printf("  p5ctl uart1 <peer|loopback>\n");
}

#ifdef CONFIG_MCXW72_RTC
static volatile sig_atomic_t g_rtc_alarm_fired = 0;

static void rtc_sig_handler(int signo)
{
  (void)signo;
  g_rtc_alarm_fired++;
}

static int cmd_rtc(int argc, char *argv[])
{
  int fd;

  if (argc < 3)
    {
      print_usage();
      return 1;
    }

  fd = open("/dev/rtc0", O_RDONLY);
  if (fd < 0)
    {
      printf("p5ctl rtc open ERROR: errno=%d\n", errno);
      return 1;
    }

  if (strcmp(argv[2], "get") == 0)
    {
      struct rtc_time rt;
      struct tm tm_val;
      bool haveset = false;
      time_t epoch;

      memset(&rt, 0, sizeof(rt));
      if (ioctl(fd, RTC_RD_TIME, (unsigned long)&rt) < 0)
        {
          printf("p5ctl rtc get ERROR: errno=%d\n", errno);
          close(fd);
          return 1;
        }

      (void)ioctl(fd, RTC_HAVE_SET_TIME, (unsigned long)&haveset);
      memcpy(&tm_val, &rt, sizeof(tm_val));
      epoch = timegm(&tm_val);
      printf("rtc0 epoch=%ld %04d-%02d-%02d %02d:%02d:%02d set=%d\n",
             (long)epoch, rt.tm_year + 1900, rt.tm_mon + 1, rt.tm_mday,
             rt.tm_hour, rt.tm_min, rt.tm_sec, haveset ? 1 : 0);
      close(fd);
      return 0;
    }

  if (strcmp(argv[2], "set") == 0 && argc >= 4)
    {
      uint32_t epoch_u32 = 0u;
      time_t epoch;
      struct rtc_time rt;

      memset(&rt, 0, sizeof(rt));
      if (!parse_strict_u32(argv[3], &epoch_u32) || epoch_u32 == 0u)
        {
          printf("p5ctl rtc set ERROR: invalid epoch\n");
          close(fd);
          return 1;
        }

      epoch = (time_t)epoch_u32;
      if (gmtime_r(&epoch, (struct tm *)&rt) == NULL)
        {
          printf("p5ctl rtc set ERROR: invalid epoch\n");
          close(fd);
          return 1;
        }

      if (ioctl(fd, RTC_SET_TIME, (unsigned long)&rt) < 0)
        {
          printf("p5ctl rtc set ERROR: errno=%d\n", errno);
          close(fd);
          return 1;
        }

      printf("p5ctl rtc set OK epoch=%lu\n", (unsigned long)epoch_u32);
      close(fd);
      return 0;
    }

  if (strcmp(argv[2], "alarm") == 0 && argc >= 4)
    {
      uint32_t rel_u32 = 0u;
      struct rtc_setrelative_s req;
      struct sigaction act;
      struct sigaction oldact;
      int wait_ms;
      int failed = 0;

      if (!parse_strict_u32(argv[3], &rel_u32) ||
          rel_u32 == 0u || rel_u32 > 3600u)
        {
          printf("p5ctl rtc alarm ERROR: invalid rel_secs\n");
          close(fd);
          return 1;
        }

      /* Negative control: reltime=0 must fail with EINVAL */

      memset(&req, 0, sizeof(req));
      req.id = 0;
      req.reltime = 0;
      req.event.sigev_notify = SIGEV_SIGNAL;
      req.event.sigev_signo = SIGUSR1;
      if (ioctl(fd, RTC_SET_RELATIVE, (unsigned long)&req) == 0 || errno != EINVAL)
        {
          printf("p5ctl rtc alarm FAIL: reltime=0 not EINVAL\n");
          failed++;
        }
      else
        {
          printf("p5ctl rtc alarm OK: reltime=0 rejected EINVAL\n");
        }

      /* Cancel test: arm 10s alarm then cancel immediately */

      req.reltime = 10;
      if (ioctl(fd, RTC_SET_RELATIVE, (unsigned long)&req) < 0 ||
          ioctl(fd, RTC_CANCEL_ALARM, 0) < 0)
        {
          printf("p5ctl rtc alarm FAIL: cancel test errno=%d\n", errno);
          failed++;
        }
      else
        {
          printf("p5ctl rtc alarm OK: cancel succeeded\n");
        }

      /* Real relative alarm wait */

      memset(&act, 0, sizeof(act));
      act.sa_handler = rtc_sig_handler;
      sigaction(SIGUSR1, &act, &oldact);
      g_rtc_alarm_fired = 0;

      req.reltime = (time_t)rel_u32;
      if (ioctl(fd, RTC_SET_RELATIVE, (unsigned long)&req) < 0)
        {
          printf("p5ctl rtc alarm FAIL: setrelative errno=%d\n", errno);
          sigaction(SIGUSR1, &oldact, NULL);
          close(fd);
          return 1;
        }

      for (wait_ms = 0; wait_ms < (int)((req.reltime + 2) * 1000); wait_ms += 50)
        {
          if (g_rtc_alarm_fired > 0)
            {
              break;
            }
          usleep(50000);
        }

      sigaction(SIGUSR1, &oldact, NULL);

      if (g_rtc_alarm_fired == 1)
        {
          printf("p5ctl rtc alarm OK: fired=1 wait_ms=%d\n", wait_ms);
        }
      else
        {
          printf("p5ctl rtc alarm FAIL: fired=%d wait_ms=%d\n",
                 (int)g_rtc_alarm_fired, wait_ms);
          failed++;
        }

      close(fd);
      printf("p5ctl rtc alarm SUMMARY: failed=%d\n", failed);
      return (failed == 0) ? 0 : 1;
    }

  close(fd);
  print_usage();
  return 1;
}
#endif

#ifdef CONFIG_MCXW72_CRC0
static uint32_t sw_crc32_ieee(const uint8_t *buf, size_t len)
{
  uint32_t crc = 0xFFFFFFFFu;
  size_t i;
  int b;

  for (i = 0; i < len; i++)
    {
      crc ^= (uint32_t)buf[i];
      for (b = 0; b < 8; b++)
        {
          crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }

  return crc ^ 0xFFFFFFFFu;
}

static uint16_t sw_crc16_ccitt_false(const uint8_t *buf, size_t len)
{
  uint16_t crc = 0xFFFFu;
  size_t i;
  int b;

  for (i = 0; i < len; i++)
    {
      crc ^= (uint16_t)((uint16_t)buf[i] << 8);
      for (b = 0; b < 8; b++)
        {
          crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u)
                                : (uint16_t)(crc << 1);
        }
    }

  return crc;
}

static uint16_t sw_crc16_modbus(const uint8_t *buf, size_t len)
{
  uint16_t crc = 0xFFFFu;
  size_t i;
  int b;

  for (i = 0; i < len; i++)
    {
      crc ^= (uint16_t)buf[i];
      for (b = 0; b < 8; b++)
        {
          crc = (crc & 1u) ? (uint16_t)((crc >> 1) ^ 0xA001u)
                           : (uint16_t)(crc >> 1);
        }
    }

  return crc;
}

static int cmd_crc_test(void)
{
  static const uint8_t kat[] = "123456789";
  uint8_t bin[256];
  uint32_t res = 0u;
  uint32_t exp;
  int failed = 0;
  int i;

  for (i = 0; i < 256; i++)
    {
      bin[i] = (uint8_t)((i * 37u + 13u) & 0xFFu);
    }

  /* 1. IEEE CRC-32 KAT ("123456789" -> 0xCBF43926) */

  if (mcxw72_crc_compute(MCXW72_CRC32_IEEE, kat, 9u, &res) == 0 &&
      res == 0xCBF43926u)
    {
      printf("p5ctl crc OK: CRC32-IEEE KAT=0x%08lx\n", (unsigned long)res);
    }
  else
    {
      printf("p5ctl crc FAIL: CRC32-IEEE KAT got=0x%08lx exp=0xCBF43926\n",
             (unsigned long)res);
      failed++;
    }

  /* 2. CRC-16/CCITT-FALSE KAT ("123456789" -> 0x29B1) */

  if (mcxw72_crc_compute(MCXW72_CRC16_CCITT_FALSE, kat, 9u, &res) == 0 &&
      res == 0x29B1u)
    {
      printf("p5ctl crc OK: CRC16-CCITT KAT=0x%04lx\n", (unsigned long)res);
    }
  else
    {
      printf("p5ctl crc FAIL: CRC16-CCITT KAT got=0x%04lx exp=0x29B1\n",
             (unsigned long)res);
      failed++;
    }

  /* 3. CRC-16/MODBUS KAT ("123456789" -> 0x4B37) */

  if (mcxw72_crc_compute(MCXW72_CRC16_MODBUS, kat, 9u, &res) == 0 &&
      res == 0x4B37u)
    {
      printf("p5ctl crc OK: CRC16-MODBUS KAT=0x%04lx\n", (unsigned long)res);
    }
  else
    {
      printf("p5ctl crc FAIL: CRC16-MODBUS KAT got=0x%04lx exp=0x4B37\n",
             (unsigned long)res);
      failed++;
    }

  /* 4. 256-byte binary cross-check vs software reference across all 3 modes */

  exp = sw_crc32_ieee(bin, sizeof(bin));
  if (mcxw72_crc_compute(MCXW72_CRC32_IEEE, bin, sizeof(bin), &res) == 0 &&
      res == exp)
    {
      printf("p5ctl crc OK: CRC32-IEEE 256B=0x%08lx\n", (unsigned long)res);
    }
  else
    {
      printf("p5ctl crc FAIL: CRC32-IEEE 256B got=0x%08lx exp=0x%08lx\n",
             (unsigned long)res, (unsigned long)exp);
      failed++;
    }

  exp = sw_crc16_ccitt_false(bin, sizeof(bin));
  if (mcxw72_crc_compute(MCXW72_CRC16_CCITT_FALSE, bin, sizeof(bin), &res) == 0 &&
      res == exp)
    {
      printf("p5ctl crc OK: CRC16-CCITT 256B=0x%04lx\n", (unsigned long)res);
    }
  else
    {
      printf("p5ctl crc FAIL: CRC16-CCITT 256B got=0x%04lx exp=0x%04lx\n",
             (unsigned long)res, (unsigned long)exp);
      failed++;
    }

  exp = sw_crc16_modbus(bin, sizeof(bin));
  if (mcxw72_crc_compute(MCXW72_CRC16_MODBUS, bin, sizeof(bin), &res) == 0 &&
      res == exp)
    {
      printf("p5ctl crc OK: CRC16-MODBUS 256B=0x%04lx\n", (unsigned long)res);
    }
  else
    {
      printf("p5ctl crc FAIL: CRC16-MODBUS 256B got=0x%04lx exp=0x%04lx\n",
             (unsigned long)res, (unsigned long)exp);
      failed++;
    }

  /* 5. Empty payload + invalid mode negative control */

  if (mcxw72_crc_compute(MCXW72_CRC32_IEEE, kat, 0u, &res) == 0 && res == 0u)
    {
      printf("p5ctl crc OK: empty CRC32=0x00000000\n");
    }
  else
    {
      printf("p5ctl crc FAIL: empty CRC32 got=0x%08lx\n", (unsigned long)res);
      failed++;
    }

  if (mcxw72_crc_compute((enum mcxw72_crc_mode_e)99, kat, 9u, &res) == -EINVAL)
    {
      printf("p5ctl crc OK: invalid mode rejected EINVAL\n");
    }
  else
    {
      printf("p5ctl crc FAIL: invalid mode not EINVAL\n");
      failed++;
    }

  printf("p5ctl crc SUMMARY: failed=%d\n", failed);
  return (failed == 0) ? 0 : 1;
}
#endif

#ifdef CONFIG_MCXW72_LPUART0
static int cmd_uart1(const char *mode)
{
  static const char payload[] = "FRDM-MCXW72-LPUART0-TTYS1-PHASE5-OK-0123456789\n";
  const size_t plen = sizeof(payload) - 1u;
  char rxbuf[64];
  size_t sent = 0u;
  size_t got = 0u;
  bool use_loopback;
  struct termios tio;
  struct termios tio_rb;
  int fd;
  struct timespec now_ts;
  int64_t deadline_ms;
  int failed = 0;

  if (strcmp(mode, "loopback") == 0)
    {
      use_loopback = true;
    }
  else if (strcmp(mode, "peer") == 0)
    {
      use_loopback = false;
    }
  else
    {
      printf("p5ctl uart1 ERROR: mode must be 'peer' or 'loopback'\n");
      return 1;
    }

  fd = open("/dev/ttyS1", O_RDWR | O_NONBLOCK);
  if (fd < 0)
    {
      printf("p5ctl uart1 open ERROR: errno=%d\n", errno);
      return 1;
    }

  /* Verify termios TCGETS / TCSETS baud rate configuration + readback */

  memset(&tio, 0, sizeof(tio));
  memset(&tio_rb, 0, sizeof(tio_rb));
  if (tcgetattr(fd, &tio) == 0)
    {
      cfmakeraw(&tio);
      cfsetspeed(&tio, 115200);
      if (tcsetattr(fd, TCSANOW, &tio) == 0 &&
          tcgetattr(fd, &tio_rb) == 0 &&
          cfgetospeed(&tio_rb) == 115200 &&
          cfgetispeed(&tio_rb) == 115200)
        {
          printf("p5ctl uart1 OK: termios 115200 raw configured\n");
        }
      else
        {
          printf("p5ctl uart1 FAIL: tcsetattr/readback errno=%d\n", errno);
          failed++;
        }
    }
  else
    {
      printf("p5ctl uart1 FAIL: tcgetattr errno=%d\n", errno);
      failed++;
    }

  /* Drain any stale bytes */

  while (read(fd, rxbuf, sizeof(rxbuf)) > 0)
    {
    }

  if (use_loopback)
    {
      mcxw72_lpuart0_set_loopback(true);
    }

  clock_gettime(CLOCK_MONOTONIC, &now_ts);
  deadline_ms = (int64_t)now_ts.tv_sec * 1000ll +
                (int64_t)(now_ts.tv_nsec / 1000000l) + 1000ll;

  while (sent < plen)
    {
      ssize_t n = write(fd, payload + sent, plen - sent);
      if (n > 0)
        {
          sent += (size_t)n;
        }
      else if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
          struct pollfd pfd = { .fd = fd, .events = POLLOUT, .revents = 0 };
          int64_t rem_ms;

          clock_gettime(CLOCK_MONOTONIC, &now_ts);
          rem_ms = deadline_ms - ((int64_t)now_ts.tv_sec * 1000ll +
                                  (int64_t)(now_ts.tv_nsec / 1000000l));
          if (rem_ms <= 0)
            {
              break;
            }

          poll(&pfd, 1, (int)rem_ms);
        }
      else
        {
          break;
        }
    }

  if (sent != plen)
    {
      printf("p5ctl uart1 FAIL: write sent=%u/%u errno=%d\n",
             (unsigned int)sent, (unsigned int)plen, errno);
      failed++;
    }
  else
    {
      memset(rxbuf, 0, sizeof(rxbuf));
      clock_gettime(CLOCK_MONOTONIC, &now_ts);
      deadline_ms = (int64_t)now_ts.tv_sec * 1000ll +
                    (int64_t)(now_ts.tv_nsec / 1000000l) + 1000ll;

      while (got < plen)
        {
          struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
          int64_t rem_ms;

          clock_gettime(CLOCK_MONOTONIC, &now_ts);
          rem_ms = deadline_ms - ((int64_t)now_ts.tv_sec * 1000ll +
                                  (int64_t)(now_ts.tv_nsec / 1000000l));
          if (rem_ms <= 0)
            {
              break;
            }

          if (poll(&pfd, 1, (int)rem_ms) > 0 && (pfd.revents & POLLIN) != 0)
            {
              ssize_t n = read(fd, rxbuf + got, plen - got);
              if (n > 0)
                {
                  got += (size_t)n;
                }
            }
        }

      if (got == plen && memcmp(rxbuf, payload, plen) == 0)
        {
          printf("p5ctl uart1 OK: mode=%s echoed %u/%u bytes exact\n",
                 mode, (unsigned int)got, (unsigned int)plen);
        }
      else
        {
          printf("p5ctl uart1 FAIL: mode=%s got=%u/%u\n",
                 mode, (unsigned int)got, (unsigned int)plen);
          failed++;
        }
    }

  if (use_loopback)
    {
      mcxw72_lpuart0_set_loopback(false);
    }

  close(fd);
  printf("p5ctl uart1 SUMMARY: mode=%s failed=%d\n", mode, failed);
  return (failed == 0) ? 0 : 1;
}
#endif

int main(int argc, char *argv[])
{
  if (argc < 2)
    {
      print_usage();
      return 1;
    }

#ifdef CONFIG_MCXW72_RTC
  if (strcmp(argv[1], "rtc") == 0)
    {
      return cmd_rtc(argc, argv);
    }
#endif

#ifdef CONFIG_MCXW72_CRC0
  if (strcmp(argv[1], "crc") == 0 && argc >= 3 && strcmp(argv[2], "test") == 0)
    {
      return cmd_crc_test();
    }
#endif

#ifdef CONFIG_MCXW72_LPUART0
  if (strcmp(argv[1], "uart1") == 0 && argc >= 3)
    {
      return cmd_uart1(argv[2]);
    }
#endif

  print_usage();
  return 1;
}
