/****************************************************************************
 * vendor/nxp/boards/mcxw72/frdm-mcxw72/src/mcxw72_wdogctl.c
 *
 * Out-of-tree NSH utility `wdogctl` for /dev/watchdog0 (MCXW727C WDOG0):
 *   wdogctl status
 *   wdogctl test <timeout_ms> <pings> <interval_ms>
 *   wdogctl expire <timeout_ms>
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>

#include <nuttx/timers/watchdog.h>

static void print_usage(void)
{
  printf("Usage:\n");
  printf("  wdogctl status\n");
  printf("  wdogctl test <timeout_ms> <pings> <interval_ms>\n");
  printf("  wdogctl expire <timeout_ms>\n");
}

int main(int argc, char *argv[])
{
  int fd;

  if (argc < 2)
    {
      print_usage();
      return 1;
    }

  fd = open("/dev/watchdog0", O_RDONLY);
  if (fd < 0)
    {
      printf("wdogctl open ERROR: errno=%d\n", errno);
      return 1;
    }

  if (strcmp(argv[1], "status") == 0)
    {
      struct watchdog_status_s st;
      if (ioctl(fd, WDIOC_GETSTATUS, (unsigned long)&st) < 0)
        {
          printf("wdogctl status ERROR: errno=%d\n", errno);
          close(fd);
          return 1;
        }

      printf("watchdog0 active=%d flags=0x%lx timeout=%lu timeleft=%lu\n",
             (st.flags & WDFLAGS_ACTIVE) ? 1 : 0,
             (unsigned long)st.flags,
             (unsigned long)st.timeout,
             (unsigned long)st.timeleft);
      close(fd);
      return 0;
    }

  if (strcmp(argv[1], "test") == 0)
    {
      unsigned long timeout_ms  = (argc >= 3) ? strtoul(argv[2], NULL, 10) : 2000ul;
      unsigned long pings       = (argc >= 4) ? strtoul(argv[3], NULL, 10) : 6ul;
      unsigned long interval_ms = (argc >= 5) ? strtoul(argv[4], NULL, 10) : 400ul;
      struct watchdog_status_s st;
      unsigned long i;
      int failed = 0;

      /* Negative controls: reject invalid timeouts (0 ms and 999999 ms) */

      if (ioctl(fd, WDIOC_SETTIMEOUT, 0ul) == 0 || errno != EINVAL)
        {
          printf("wdogctl test FAIL: timeout=0 not rejected EINVAL\n");
          failed++;
        }
      else
        {
          printf("wdogctl test OK: timeout=0 rejected EINVAL\n");
        }

      if (ioctl(fd, WDIOC_SETTIMEOUT, 999999ul) == 0 || errno != EINVAL)
        {
          printf("wdogctl test FAIL: timeout=999999 not rejected EINVAL\n");
          failed++;
        }
      else
        {
          printf("wdogctl test OK: timeout=999999 rejected EINVAL\n");
        }

      if (ioctl(fd, WDIOC_SETTIMEOUT, timeout_ms) < 0)
        {
          printf("wdogctl test FAIL: SETTIMEOUT(%lu) errno=%d\n", timeout_ms, errno);
          close(fd);
          return 1;
        }

      if (ioctl(fd, WDIOC_START, 0) < 0)
        {
          printf("wdogctl test FAIL: START errno=%d\n", errno);
          close(fd);
          return 1;
        }

      for (i = 0; i < pings; i++)
        {
          usleep((useconds_t)(interval_ms * 1000ul));
          if (ioctl(fd, WDIOC_GETSTATUS, (unsigned long)&st) < 0 ||
              (st.flags & WDFLAGS_ACTIVE) == 0u)
            {
              printf("wdogctl test FAIL: status inactive at ping %lu\n", i);
              failed++;
            }
          else if (i == 0 && st.timeleft >= st.timeout)
            {
              printf("wdogctl test FAIL: counter did not advance (timeleft=%lu timeout=%lu)\n",
                     (unsigned long)st.timeleft, (unsigned long)st.timeout);
              failed++;
            }

          if (ioctl(fd, WDIOC_KEEPALIVE, 0) < 0)
            {
              printf("wdogctl test FAIL: KEEPALIVE errno=%d\n", errno);
              failed++;
            }
        }

      printf("wdogctl test OK: sustained %lu keepalives (timeout=%lu interval=%lu last_left=%lu)\n",
             pings, timeout_ms, interval_ms, (unsigned long)st.timeleft);

      if (ioctl(fd, WDIOC_STOP, 0) < 0)
        {
          printf("wdogctl test FAIL: STOP errno=%d\n", errno);
          failed++;
        }
      else if (ioctl(fd, WDIOC_GETSTATUS, (unsigned long)&st) < 0 ||
               (st.flags & WDFLAGS_ACTIVE) != 0u)
        {
          printf("wdogctl test FAIL: still active after STOP\n");
          failed++;
        }
      else
        {
          printf("wdogctl test OK: stopped cleanly\n");
        }

      close(fd);
      printf("wdogctl test SUMMARY: failed=%d\n", failed);
      return (failed == 0) ? 0 : 1;
    }

  if (strcmp(argv[1], "expire") == 0)
    {
      unsigned long timeout_ms = (argc >= 3) ? strtoul(argv[2], NULL, 10) : 200ul;

      if (ioctl(fd, WDIOC_SETTIMEOUT, timeout_ms) < 0 ||
          ioctl(fd, WDIOC_START, 0) < 0)
        {
          printf("wdogctl expire ERROR: errno=%d\n", errno);
          close(fd);
          return 1;
        }

      printf("wdogctl EXPIRE armed timeout=%lu ms (withholding keepalive)\n", timeout_ms);
      fflush(stdout);
      close(fd);
      return 0;
    }

  close(fd);
  print_usage();
  return 1;
}
