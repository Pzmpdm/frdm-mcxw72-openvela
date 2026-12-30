/****************************************************************************
 * vendor/nxp/boards/mcxw72/frdm-mcxw72/src/mcxw72_pwmctl.c
 *
 * Out-of-tree NSH utility `pwmctl` for /dev/pwm0 (TPM0 3-channel RGB PWM):
 *   CH1 = TPM0_CH0 (PTA21, D13 Red)
 *   CH2 = TPM0_CH1 (PTA20, D13 Blue)
 *   CH3 = TPM0_CH2 (PTA19, D13 Green)
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>

#include <nuttx/timers/pwm.h>
#include <nuttx/leds/userled.h>

#include "hardware/mcxw72_memorymap.h"

static void print_usage(void)
{
  printf("Usage:\n");
  printf("  pwmctl rgb <freq_hz> <r_pct> <g_pct> <b_pct> [duration_ms]\n");
  printf("  pwmctl raw <freq_hz> <ch1_u16> <ch2_u16> <ch3_u16> [duration_ms]\n");
  printf("  pwmctl ramp <freq_hz> <steps> <step_ms>\n");
  printf("  pwmctl uled <hex_mask>\n");
  printf("  pwmctl race\n");
  printf("  pwmctl test\n");
}

static ub16_t pct_to_ub16(unsigned long pct)
{
  if (pct == 0ul)
    {
      return 0u;
    }

  if (pct >= 100ul)
    {
      return 0xFFFFu;
    }

  return (ub16_t)((pct * 65536ul + 50ul) / 100ul);
}

static int apply_raw(int fd, uint32_t freq, ub16_t ch1, ub16_t ch2, ub16_t ch3,
                     bool do_start)
{
  struct pwm_info_s info;

  memset(&info, 0, sizeof(info));
  info.frequency           = freq;
  info.channels[0].channel = 1; /* TPM0_CH0: Red */
  info.channels[0].duty    = ch1;
  info.channels[0].cpol    = PWM_CPOL_LOW;
  info.channels[1].channel = 2; /* TPM0_CH1: Blue */
  info.channels[1].duty    = ch2;
  info.channels[1].cpol    = PWM_CPOL_LOW;
  info.channels[2].channel = 3; /* TPM0_CH2: Green */
  info.channels[2].duty    = ch3;
  info.channels[2].cpol    = PWM_CPOL_LOW;

  if (ioctl(fd, PWMIOC_SETCHARACTERISTICS, (unsigned long)&info) < 0)
    {
      return -errno;
    }

  if (do_start)
    {
      if (ioctl(fd, PWMIOC_START, 0) < 0)
        {
          return -errno;
        }
    }

  return 0;
}

static int run_selftest(void)
{
  struct pwm_info_s info;
  struct pwm_info_s rd;
  int fd;
  int ufd;
  int ret;
  int failed = 0;

  fd = open("/dev/pwm0", O_RDONLY);
  if (fd < 0)
    {
      printf("pwmctl test ERROR: open(/dev/pwm0) errno=%d\n", errno);
      return 1;
    }

  /* 1. Reject invalid frequency (0 Hz and 2 MHz) */

  memset(&info, 0, sizeof(info));
  info.frequency = 0;
  info.channels[0].channel = 1;
  info.channels[0].duty = 0x8000u;
  ioctl(fd, PWMIOC_SETCHARACTERISTICS, (unsigned long)&info);
  ret = ioctl(fd, PWMIOC_START, 0);
  if (ret == 0 || errno != EINVAL)
    {
      printf("pwmctl test FAIL: freq=0 expected EINVAL got ret=%d errno=%d\n",
             ret, errno);
      failed++;
    }
  else
    {
      printf("pwmctl test OK: freq=0 rejected EINVAL\n");
    }

  info.frequency = 2000000u;
  ioctl(fd, PWMIOC_SETCHARACTERISTICS, (unsigned long)&info);
  ret = ioctl(fd, PWMIOC_START, 0);
  if (ret == 0 || errno != EINVAL)
    {
      printf("pwmctl test FAIL: freq=2MHz expected EINVAL got ret=%d errno=%d\n",
             ret, errno);
      failed++;
    }
  else
    {
      printf("pwmctl test OK: freq=2MHz rejected EINVAL\n");
    }

  /* 2. Reject invalid channel (4), negative channel (-2), duplicate channel, duty > 0x10000 */

  info.frequency = 1000u;
  info.channels[0].channel = 4;
  ioctl(fd, PWMIOC_SETCHARACTERISTICS, (unsigned long)&info);
  ret = ioctl(fd, PWMIOC_START, 0);
  if (ret == 0 || errno != EINVAL)
    {
      printf("pwmctl test FAIL: ch=4 expected EINVAL got ret=%d errno=%d\n",
             ret, errno);
      failed++;
    }
  else
    {
      printf("pwmctl test OK: ch=4 rejected EINVAL\n");
    }

  info.channels[0].channel = -2;
  ioctl(fd, PWMIOC_SETCHARACTERISTICS, (unsigned long)&info);
  ret = ioctl(fd, PWMIOC_START, 0);
  if (ret == 0 || errno != EINVAL)
    {
      printf("pwmctl test FAIL: ch=-2 expected EINVAL got ret=%d errno=%d\n",
             ret, errno);
      failed++;
    }
  else
    {
      printf("pwmctl test OK: ch=-2 rejected EINVAL\n");
    }

  memset(&info, 0, sizeof(info));
  info.frequency = 1000u;
  info.channels[0].channel = 1;
  info.channels[0].duty = 0x4000u;
  info.channels[1].channel = 1; /* duplicate */
  info.channels[1].duty = 0x8000u;
  ioctl(fd, PWMIOC_SETCHARACTERISTICS, (unsigned long)&info);
  ret = ioctl(fd, PWMIOC_START, 0);
  if (ret == 0 || errno != EINVAL)
    {
      printf("pwmctl test FAIL: dup ch expected EINVAL got ret=%d errno=%d\n",
             ret, errno);
      failed++;
    }
  else
    {
      printf("pwmctl test OK: duplicate channel rejected EINVAL\n");
    }

  memset(&info, 0, sizeof(info));
  info.frequency = 1000u;
  info.channels[0].channel = 1;
  info.channels[0].duty = 0x10001u;
  ioctl(fd, PWMIOC_SETCHARACTERISTICS, (unsigned long)&info);
  ret = ioctl(fd, PWMIOC_START, 0);
  if (ret == 0 || errno != EINVAL)
    {
      printf("pwmctl test FAIL: duty>100%% expected EINVAL got ret=%d errno=%d\n",
             ret, errno);
      failed++;
    }
  else
    {
      printf("pwmctl test OK: duty>100%% rejected EINVAL\n");
    }

  /* 3. Valid start + GETCHARACTERISTICS round-trip + on-the-fly RGB update */

  ret = apply_raw(fd, 1000u, 0x4000u, 0x8000u, 0xC000u, true);
  if (ret < 0)
    {
      printf("pwmctl test FAIL: start 1kHz 25/50/75%% err=%d\n", ret);
      failed++;
    }
  else
    {
      memset(&rd, 0, sizeof(rd));
      if (ioctl(fd, PWMIOC_GETCHARACTERISTICS, (unsigned long)&rd) == 0 &&
          rd.frequency == 1000u &&
          rd.channels[0].duty == 0x4000u &&
          rd.channels[1].duty == 0x8000u &&
          rd.channels[2].duty == 0xC000u)
        {
          printf("pwmctl test OK: 1kHz 25/50/75%% GET round-trip\n");
        }
      else
        {
          printf("pwmctl test FAIL: GET mismatch freq=%lu\n",
                 (unsigned long)rd.frequency);
          failed++;
        }
    }

  /* 4. Live duty update to 100% / 0% / 50% without stopping */

  ret = apply_raw(fd, 1000u, 0xFFFFu, 0x0000u, 0x8000u, false);
  if (ret < 0)
    {
      printf("pwmctl test FAIL: live update err=%d\n", ret);
      failed++;
    }
  else
    {
      printf("pwmctl test OK: live update 100/0/50%%\n");
    }

  /* 5. Verify /dev/userleds D14 independence while /dev/pwm0 owns D13 */

  ufd = open("/dev/userleds", O_WRONLY);
  if (ufd >= 0)
    {
      userled_set_t set = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3);
      if (ioctl(ufd, ULEDIOC_SETALL, (unsigned long)set) == 0)
        {
          printf("pwmctl test OK: userleds SETALL issued (D14 ON, D13 isolated)\n");
        }
      else
        {
          printf("pwmctl test FAIL: userleds SETALL errno=%d\n", errno);
          failed++;
        }

      set = 0u;
      (void)ioctl(ufd, ULEDIOC_SETALL, (unsigned long)set);
      close(ufd);
    }
  else
    {
      printf("pwmctl test FAIL: open(/dev/userleds) errno=%d\n", errno);
      failed++;
    }

  /* 6. Clean stop */

  if (ioctl(fd, PWMIOC_STOP, 0) < 0)
    {
      printf("pwmctl test FAIL: PWMIOC_STOP errno=%d\n", errno);
      failed++;
    }
  else
    {
      printf("pwmctl test OK: stopped cleanly\n");
    }

  close(fd);
  printf("pwmctl test SUMMARY: failed=%d\n", failed);
  return (failed == 0) ? 0 : 1;
}

static volatile bool g_race_stop = false;
static volatile uint32_t g_race_d14_toggles = 0u;

static void *uled_stress_thread(void *arg)
{
  int ufd = open("/dev/userleds", O_WRONLY);
  bool on = true;
  (void)arg;

  if (ufd < 0)
    {
      return NULL;
    }

  while (!g_race_stop)
    {
      userled_set_t mask = on ? 0x0Fu : 0x00u;
      if (ioctl(ufd, ULEDIOC_SETALL, (unsigned long)mask) == 0)
        {
          g_race_d14_toggles++;
        }
      on = !on;
      sched_yield();
    }

  (void)ioctl(ufd, ULEDIOC_SETALL, (unsigned long)0x00u);
  close(ufd);
  return NULL;
}

static int run_race_test(void)
{
  const uint32_t d13_mask = (1u << 19) | (1u << 20) | (1u << 21);
  volatile uint32_t *gpioa_pdor =
    (volatile uint32_t *)MCXW72_RGPIO_PDOR(MCXW72_GPIOA_BASE);
  pthread_t th;
  int glitches = 0;
  int cycle;

  g_race_stop = false;
  g_race_d14_toggles = 0u;
  if (pthread_create(&th, NULL, uled_stress_thread, NULL) != 0)
    {
      printf("pwmctl race ERROR: pthread_create failed\n");
      return 1;
    }

  uint32_t d14_during_pwm = 0u;
  for (cycle = 0; cycle < 20; cycle++)
    {
      int fd = open("/dev/pwm0", O_RDONLY);
      uint32_t d14_before;
      int sample;

      if (fd < 0)
        {
          glitches++;
          break;
        }

      d14_before = g_race_d14_toggles;

      /* While /dev/pwm0 is open-and-stopped, D13 PDOR bits [21:19] MUST
       * remain HIGH (111b = active-low OFF) despite concurrent userleds writes. */

      for (sample = 0; sample < 20; sample++)
        {
          if (((*gpioa_pdor) & d13_mask) != d13_mask)
            {
              glitches++;
            }
          sched_yield();
        }

      if (apply_raw(fd, 1000u, 0x4000u, 0x8000u, 0xC000u, true) < 0)
        {
          glitches++;
        }
      sched_yield();
      if (ioctl(fd, PWMIOC_STOP, 0) < 0)
        {
          glitches++;
        }
      if (((*gpioa_pdor) & d13_mask) != d13_mask)
        {
          glitches++;
        }
      d14_during_pwm += (g_race_d14_toggles - d14_before);
      close(fd);
    }

  g_race_stop = true;
  pthread_join(th, NULL);

  printf("pwmctl race SUMMARY: cycles=20 d14_ops=%lu d14_during_pwm=%lu d13_glitches=%d\n",
         (unsigned long)g_race_d14_toggles, (unsigned long)d14_during_pwm, glitches);
  return (glitches == 0 && d14_during_pwm > 0u) ? 0 : 1;
}

int main(int argc, char *argv[])
{
  int fd;
  int ret;

  if (argc < 2)
    {
      print_usage();
      return 1;
    }

  if (strcmp(argv[1], "test") == 0)
    {
      return run_selftest();
    }

  if (strcmp(argv[1], "race") == 0)
    {
      return run_race_test();
    }

  if (strcmp(argv[1], "uled") == 0)
    {
      userled_set_t mask;
      int ufd;

      if (argc < 3)
        {
          print_usage();
          return 1;
        }

      mask = (userled_set_t)strtoul(argv[2], NULL, 0);
      ufd = open("/dev/userleds", O_WRONLY);
      if (ufd < 0)
        {
          printf("pwmctl uled open ERROR: errno=%d\n", errno);
          return 1;
        }

      if (ioctl(ufd, ULEDIOC_SETALL, (unsigned long)mask) < 0)
        {
          printf("pwmctl uled SETALL ERROR: errno=%d\n", errno);
          close(ufd);
          return 1;
        }

      close(ufd);
      printf("pwmctl uled OK mask=0x%02x\n", (unsigned int)mask);
      return 0;
    }

  if (strcmp(argv[1], "rgb") == 0 || strcmp(argv[1], "raw") == 0)
    {
      uint32_t freq;
      ub16_t ch1;
      ub16_t ch2;
      ub16_t ch3;
      unsigned long dur_ms;

      if (argc < 6)
        {
          print_usage();
          return 1;
        }

      freq = (uint32_t)strtoul(argv[2], NULL, 0);
      if (strcmp(argv[1], "rgb") == 0)
        {
          /* Map human R, G, B -> hardware CH1=Red, CH2=Blue, CH3=Green */

          ch1 = pct_to_ub16(strtoul(argv[3], NULL, 0)); /* Red */
          ch3 = pct_to_ub16(strtoul(argv[4], NULL, 0)); /* Green */
          ch2 = pct_to_ub16(strtoul(argv[5], NULL, 0)); /* Blue */
        }
      else
        {
          ch1 = (ub16_t)strtoul(argv[3], NULL, 0);
          ch2 = (ub16_t)strtoul(argv[4], NULL, 0);
          ch3 = (ub16_t)strtoul(argv[5], NULL, 0);
        }

      dur_ms = (argc >= 7) ? strtoul(argv[6], NULL, 0) : 500ul;

      fd = open("/dev/pwm0", O_RDONLY);
      if (fd < 0)
        {
          printf("pwmctl open ERROR: errno=%d\n", errno);
          return 1;
        }

      ret = apply_raw(fd, freq, ch1, ch2, ch3, true);
      if (ret < 0)
        {
          printf("pwmctl start ERROR: errno=%d\n", -ret);
          close(fd);
          return 1;
        }

      printf("pwmctl RUNNING freq=%lu ch1=0x%04lx ch2=0x%04lx ch3=0x%04lx dur_ms=%lu\n",
             (unsigned long)freq, (unsigned long)ch1, (unsigned long)ch2,
             (unsigned long)ch3, dur_ms);
      fflush(stdout);

      if (dur_ms > 0ul)
        {
          usleep((useconds_t)(dur_ms * 1000ul));
        }

      (void)ioctl(fd, PWMIOC_STOP, 0);
      close(fd);
      printf("pwmctl STOPPED\n");
      return 0;
    }

  if (strcmp(argv[1], "ramp") == 0)
    {
      uint32_t freq = (argc >= 3) ? (uint32_t)strtoul(argv[2], NULL, 0) : 1000u;
      unsigned long steps = (argc >= 4) ? strtoul(argv[3], NULL, 0) : 5ul;
      unsigned long step_ms = (argc >= 5) ? strtoul(argv[4], NULL, 0) : 80ul;
      unsigned long s;
      int phase;

      if (steps == 0ul)
        {
          steps = 1ul;
        }

      fd = open("/dev/pwm0", O_RDONLY);
      if (fd < 0)
        {
          printf("pwmctl open ERROR: errno=%d\n", errno);
          return 1;
        }

      for (phase = 0; phase < 3; phase++)
        {
          for (s = 0; s <= steps; s++)
            {
              ub16_t d = (ub16_t)((s * 0xFFFFul) / steps);
              ub16_t c1 = (phase == 0) ? d : 0u; /* Red */
              ub16_t c3 = (phase == 1) ? d : 0u; /* Green */
              ub16_t c2 = (phase == 2) ? d : 0u; /* Blue */
              ret = apply_raw(fd, freq, c1, c2, c3, (phase == 0 && s == 0));
              if (ret < 0)
                {
                  printf("pwmctl ramp ERROR: errno=%d\n", -ret);
                  (void)ioctl(fd, PWMIOC_STOP, 0);
                  close(fd);
                  return 1;
                }

              usleep((useconds_t)(step_ms * 1000ul));
            }
        }

      (void)ioctl(fd, PWMIOC_STOP, 0);
      close(fd);
      printf("pwmctl RAMP OK freq=%lu steps=%lu\n", (unsigned long)freq, steps);
      return 0;
    }

  print_usage();
  return 1;
}
