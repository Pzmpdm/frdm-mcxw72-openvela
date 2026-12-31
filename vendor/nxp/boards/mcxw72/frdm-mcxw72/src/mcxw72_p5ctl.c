/****************************************************************************
 * vendor/nxp/boards/mcxw72/frdm-mcxw72/src/mcxw72_p5ctl.c
 *
 * Out-of-tree NSH utility `p5ctl` for Phase 5 peripherals:
 *   p5ctl rtc get | set <epoch> | alarm <rel_sec> | alarm_only <rel_sec>
 *   p5ctl crc test
 *   p5ctl uart1 <peer|loopback>
 *   p5ctl timers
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
#if defined(CONFIG_MCXW72_LPTMR0) && defined(CONFIG_MCXW72_LPIT0)
#  include <nuttx/timers/timer.h>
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
  printf("  p5ctl rtc get | set <epoch_secs> | alarm <rel_secs> | alarm_only <rel_secs>\n");
  printf("  p5ctl crc test\n");
  printf("  p5ctl uart1 <peer|loopback>\n");
  printf("  p5ctl timers\n");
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

  if ((strcmp(argv[2], "alarm") == 0 || strcmp(argv[2], "alarm_only") == 0) &&
      argc >= 4)
    {
      bool full_suite = (strcmp(argv[2], "alarm") == 0);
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

      memset(&req, 0, sizeof(req));
      req.id = 0;
      req.event.sigev_notify = SIGEV_SIGNAL;
      req.event.sigev_signo = SIGUSR1;

      if (full_suite)
        {
          /* Negative control: reltime=0 must fail with EINVAL */

          req.reltime = 0;
          if (ioctl(fd, RTC_SET_RELATIVE, (unsigned long)&req) == 0 ||
              errno != EINVAL)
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
        }

      /* Arm signal handler BEFORE RTC_SET_RELATIVE so boundary-immediate
       * delivery (M-03) is captured deterministically.
       */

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

      if (g_rtc_alarm_fired != 1)
        {
          /* R7-m02: Cancel any still-armed alarm before restoring signal
           * handler and closing fd (NuttX rtc_close does not auto-cancel).
           */

          if (ioctl(fd, RTC_CANCEL_ALARM, 0) < 0)
            {
              printf("p5ctl rtc alarm FAIL: timeout cancel errno=%d\n", errno);
            }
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
static bool termios_is_raw_8n1(const struct termios *tio, speed_t exp_baud)
{
  if (cfgetospeed(tio) != exp_baud || cfgetispeed(tio) != exp_baud)
    {
      return false;
    }

  if ((tio->c_cflag & CSIZE) != CS8 ||
      (tio->c_cflag & (PARENB | CSTOPB)) != 0u)
    {
      return false;
    }

  /* Verify every flag cleared by NuttX cfmakeraw() (R2-m01) */

  if ((tio->c_iflag & (IGNBRK | BRKINT | PARMRK | ISTRIP |
                       INLCR | IGNCR | ICRNL | IXON)) != 0u)
    {
      return false;
    }

  if ((tio->c_oflag & OPOST) != 0u)
    {
      return false;
    }

  if ((tio->c_lflag & (ECHO | ECHONL | ICANON | ISIG | IEXTEN)) != 0u)
    {
      return false;
    }

  return true;
}

static int cmd_uart1(const char *mode)
{
  static const char payload[] = "FRDM-MCXW72-LPUART0-TTYS1-PHASE5-OK-0123456789\n";
  const size_t plen = sizeof(payload) - 1u;
  char rxbuf[64];
  size_t sent = 0u;
  size_t got = 0u;
  bool use_loopback;
  struct termios tio;
  struct termios tio_bad;
  struct termios tio_rb;
  struct timespec now_ts;
  int64_t deadline_ms;
  uint32_t baud_orig;
  uint32_t baud_921600;
  uint32_t baud_115200;
  int fd;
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

  baud_orig = mcxw72_lpuart0_get_baud_reg();

  /* 1. Negative controls (M-02 / M-04):
   *    - Unachievable baud (2,600,000 bps -> min error +2.56% > 2.5% @ 96 MHz) -> EINVAL
   *    - Unsupported framing (PARENB, CS7) -> EINVAL
   *    - Hardware BAUD register must remain untouched on every rejection
   */

  memset(&tio, 0, sizeof(tio));
  if (tcgetattr(fd, &tio) != 0)
    {
      printf("p5ctl uart1 FAIL: tcgetattr errno=%d\n", errno);
      close(fd);
      return 1;
    }

  tio_bad = tio;
  cfmakeraw(&tio_bad);
  cfsetspeed(&tio_bad, 2600000);
  if (tcsetattr(fd, TCSANOW, &tio_bad) == 0 || errno != EINVAL ||
      mcxw72_lpuart0_get_baud_reg() != baud_orig)
    {
      printf("p5ctl uart1 FAIL: baud=2600000 not rejected cleanly\n");
      failed++;
    }
  else
    {
      printf("p5ctl uart1 OK: baud=2600000 rejected EINVAL (hw unchanged)\n");
    }

  /* Strict 2.5% boundary counterexample (R2-M02): 2,601,623 bps has +2.5001% error */

  tio_bad = tio;
  cfmakeraw(&tio_bad);
  cfsetspeed(&tio_bad, 2601623);
  if (tcsetattr(fd, TCSANOW, &tio_bad) == 0 || errno != EINVAL ||
      mcxw72_lpuart0_get_baud_reg() != baud_orig)
    {
      printf("p5ctl uart1 FAIL: baud=2601623 not rejected cleanly\n");
      failed++;
    }
  else
    {
      printf("p5ctl uart1 OK: baud=2601623 rejected EINVAL (hw unchanged)\n");
    }

  tio_bad = tio;
  cfmakeraw(&tio_bad);
  cfsetspeed(&tio_bad, 921600);
  tio_bad.c_cflag |= PARENB;
  if (tcsetattr(fd, TCSANOW, &tio_bad) == 0 || errno != EINVAL ||
      mcxw72_lpuart0_get_baud_reg() != baud_orig)
    {
      printf("p5ctl uart1 FAIL: PARENB not rejected cleanly\n");
      failed++;
    }
  else
    {
      printf("p5ctl uart1 OK: PARENB rejected EINVAL (hw unchanged)\n");
    }

  tio_bad = tio;
  cfmakeraw(&tio_bad);
  cfsetspeed(&tio_bad, 921600);
  tio_bad.c_cflag = (tio_bad.c_cflag & ~CSIZE) | CS7;
  if (tcsetattr(fd, TCSANOW, &tio_bad) == 0 || errno != EINVAL ||
      mcxw72_lpuart0_get_baud_reg() != baud_orig)
    {
      printf("p5ctl uart1 FAIL: CS7 not rejected cleanly\n");
      failed++;
    }
  else
    {
      printf("p5ctl uart1 OK: CS7 rejected EINVAL (hw unchanged)\n");
    }

  /* 2. Genuine hardware baud reconfiguration (M-04):
   *    Change 115200 -> 921600 (forces NuttX serial.c to invoke lower-half
   *    TCSETS) and verify BAUD reg == 0x19000004 (OSR=25/26x, SBR=4, +0.16%)
   *    plus full raw-mode flag readback.
   */

  cfmakeraw(&tio);
  cfsetspeed(&tio, 921600);
  memset(&tio_rb, 0, sizeof(tio_rb));
  if (tcsetattr(fd, TCSANOW, &tio) == 0 &&
      tcgetattr(fd, &tio_rb) == 0 &&
      termios_is_raw_8n1(&tio_rb, 921600))
    {
      baud_921600 = mcxw72_lpuart0_get_baud_reg();
      if (baud_921600 != baud_orig && baud_921600 == 0x19000004u)
        {
          printf("p5ctl uart1 OK: termios 921600 raw reconfigured hw_baud=0x%08lx\n",
                 (unsigned long)baud_921600);
        }
      else
        {
          printf("p5ctl uart1 FAIL: 921600 hw_baud=0x%08lx exp=0x19000004\n",
                 (unsigned long)baud_921600);
          failed++;
        }
    }
  else
    {
      printf("p5ctl uart1 FAIL: 921600 tcsetattr/readback errno=%d\n", errno);
      failed++;
    }

  /* 3. Reconfigure back to 115200 raw and verify BAUD reg == 0x10000031
   *    (OSR=16/17x, SBR=49, 115246 bps, +0.04% error) + raw flags.
   */

  cfmakeraw(&tio);
  cfsetspeed(&tio, 115200);
  memset(&tio_rb, 0, sizeof(tio_rb));
  if (tcsetattr(fd, TCSANOW, &tio) == 0 &&
      tcgetattr(fd, &tio_rb) == 0 &&
      termios_is_raw_8n1(&tio_rb, 115200))
    {
      baud_115200 = mcxw72_lpuart0_get_baud_reg();
      if (baud_115200 == 0x10000031u)
        {
          printf("p5ctl uart1 OK: termios 115200 raw configured hw_baud=0x%08lx\n",
                 (unsigned long)baud_115200);
        }
      else
        {
          printf("p5ctl uart1 FAIL: 115200 hw_baud=0x%08lx exp=0x10000031\n",
                 (unsigned long)baud_115200);
          failed++;
        }
    }
  else
    {
      printf("p5ctl uart1 FAIL: 115200 tcsetattr/readback errno=%d\n", errno);
      failed++;
    }

  /* Drain any stale bytes */

  while (read(fd, rxbuf, sizeof(rxbuf)) > 0)
    {
    }

  if (use_loopback)
    {
      if (mcxw72_lpuart0_set_loopback(true) != 0)
        {
          printf("p5ctl uart1 FAIL: enable loopback failed\n");
          close(fd);
          return 1;
        }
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
      (void)mcxw72_lpuart0_set_loopback(false);
    }

  close(fd);
  printf("p5ctl uart1 SUMMARY: mode=%s failed=%d\n", mode, failed);
  return (failed == 0) ? 0 : 1;
}
#endif

#if defined(CONFIG_MCXW72_LPTMR0) && defined(CONFIG_MCXW72_LPIT0)
static volatile sig_atomic_t g_t0_sigs = 0;
static volatile sig_atomic_t g_t1_sigs = 0;

static void timers_sig_handler(int signo)
{
  if (signo == SIGUSR1)
    {
      g_t0_sigs++;
    }
  else if (signo == SIGUSR2)
    {
      g_t1_sigs++;
    }
}

/* Simultaneous independent coexistence test for /dev/timer0 (LPTMR0 32.768kHz
 * IRQ 34) and /dev/timer1 (LPIT0 48MHz IRQ 36) running concurrently.
 */

static int cmd_timers_coex(void)
{
  struct timer_notify_s n0;
  struct timer_notify_s n1;
  struct timer_status_s st0;
  struct timer_status_s st1;
  struct sigaction act;
  struct sigaction old1;
  struct sigaction old2;
  uint32_t mid0 = 0u;
  uint32_t mid1 = 0u;
  bool mid0_ok = false;
  bool mid1_ok = false;
  int fd0;
  int fd1;
  int i;
  int s0_stop;
  int s1_stop;
  int failed = 0;

  fd0 = open("/dev/timer0", O_RDONLY);
  fd1 = open("/dev/timer1", O_RDONLY);
  if (fd0 < 0 || fd1 < 0)
    {
      printf("p5ctl timers open ERROR: fd0=%d fd1=%d errno=%d\n",
             fd0, fd1, errno);
      if (fd0 >= 0) close(fd0);
      if (fd1 >= 0) close(fd1);
      return 1;
    }

  memset(&act, 0, sizeof(act));
  act.sa_handler = timers_sig_handler;
  sigaction(SIGUSR1, &act, &old1);
  sigaction(SIGUSR2, &act, &old2);
  g_t0_sigs = 0;
  g_t1_sigs = 0;

  memset(&n0, 0, sizeof(n0));
  n0.pid = getpid();
  n0.periodic = true;
  n0.event.sigev_notify = SIGEV_SIGNAL;
  n0.event.sigev_signo = SIGUSR1;

  memset(&n1, 0, sizeof(n1));
  n1.pid = getpid();
  n1.periodic = true;
  n1.event.sigev_notify = SIGEV_SIGNAL;
  n1.event.sigev_signo = SIGUSR2;

  if (ioctl(fd0, TCIOC_SETTIMEOUT, 80000) < 0 ||
      ioctl(fd1, TCIOC_SETTIMEOUT, 50000) < 0 ||
      ioctl(fd0, TCIOC_NOTIFICATION, (unsigned long)&n0) < 0 ||
      ioctl(fd1, TCIOC_NOTIFICATION, (unsigned long)&n1) < 0 ||
      ioctl(fd0, TCIOC_START, 0) < 0 ||
      ioctl(fd1, TCIOC_START, 0) < 0)
    {
      printf("p5ctl timers FAIL: start/config errno=%d\n", errno);
      failed++;
    }
  else
    {
      for (i = 0; i < 18; i++)
        {
          usleep(20000);
          if (ioctl(fd0, TCIOC_GETSTATUS, (unsigned long)&st0) == 0 &&
              st0.flags == (TCFLAGS_ACTIVE | TCFLAGS_HANDLER) &&
              st0.timeleft > 0u && st0.timeleft < st0.timeout)
            {
              mid0 = st0.timeleft;
              mid0_ok = true;
            }
          if (ioctl(fd1, TCIOC_GETSTATUS, (unsigned long)&st1) == 0 &&
              st1.flags == (TCFLAGS_ACTIVE | TCFLAGS_HANDLER) &&
              st1.timeleft > 0u && st1.timeleft < st1.timeout)
            {
              mid1 = st1.timeleft;
              mid1_ok = true;
            }
        }
    }

  (void)ioctl(fd0, TCIOC_STOP, 0);
  (void)ioctl(fd1, TCIOC_STOP, 0);
  s0_stop = (int)g_t0_sigs;
  s1_stop = (int)g_t1_sigs;

  /* Verify no further signals arrive after STOP */

  usleep(120000);
  if ((int)g_t0_sigs != s0_stop || (int)g_t1_sigs != s1_stop)
    {
      printf("p5ctl timers FAIL: post-stop signals t0=%d->%d t1=%d->%d\n",
             s0_stop, (int)g_t0_sigs, s1_stop, (int)g_t1_sigs);
      failed++;
    }

  if (!mid0_ok || !mid1_ok || s0_stop < 3 || s1_stop < 5)
    {
      printf("p5ctl timers FAIL: t0_sigs=%d mid0=%lu(ok=%d) t1_sigs=%d mid1=%lu(ok=%d)\n",
             s0_stop, (unsigned long)mid0, mid0_ok ? 1 : 0,
             s1_stop, (unsigned long)mid1, mid1_ok ? 1 : 0);
      failed++;
    }
  else
    {
      printf("p5ctl timers OK: simultaneous t0(LPTMR0) sigs=%d mid=%lu/80000 t1(LPIT0) sigs=%d mid=%lu/50000\n",
             s0_stop, (unsigned long)mid0, s1_stop, (unsigned long)mid1);
    }

  sigaction(SIGUSR1, &old1, NULL);
  sigaction(SIGUSR2, &old2, NULL);
  close(fd0);
  close(fd1);

  printf("p5ctl timers SUMMARY: failed=%d\n", failed);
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

#if defined(CONFIG_MCXW72_LPTMR0) && defined(CONFIG_MCXW72_LPIT0)
  if (strcmp(argv[1], "timers") == 0)
    {
      return cmd_timers_coex();
    }
#endif

  print_usage();
  return 1;
}
