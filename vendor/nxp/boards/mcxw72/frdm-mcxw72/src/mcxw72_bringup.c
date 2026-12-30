/****************************************************************************
 * vendor/nxp/boards/mcxw72/frdm-mcxw72/src/mcxw72_bringup.c
 ****************************************************************************/

#include <nuttx/config.h>

#include <sys/mount.h>
#include <debug.h>
#include <errno.h>
#include <stdio.h>

#include <nuttx/board.h>
#include <nuttx/fs/fs.h>
#include <arch/board/board.h>

#ifdef CONFIG_USERLED_LOWER
#  include <nuttx/leds/userled.h>
#endif

#ifdef CONFIG_INPUT_BUTTONS_LOWER
#  include <nuttx/input/buttons.h>
#endif

#ifdef CONFIG_MCXW72_LPSPI1
#  include <nuttx/spi/spi.h>
#  include <nuttx/mtd/mtd.h>
#  include "mcxw72_lpspi.h"
#endif

#ifdef CONFIG_MCXW72_LPI2C1
#  include <nuttx/i2c/i2c_master.h>
#  include "mcxw72_lpi2c.h"
#endif

#ifdef CONFIG_MCXW72_LPTMR0
#  include "mcxw72_lptmr.h"
#endif

#ifdef CONFIG_MCXW72_TPM0_PWM
#  include "mcxw72_tpm.h"
#endif

#ifdef CONFIG_MCXW72_WDOG0
#  include "mcxw72_wdog.h"
#endif

#ifdef CONFIG_MCXW72_RTC
#  include "mcxw72_rtc.h"
#endif

#ifdef CONFIG_MCXW72_LPIT0
#  include "mcxw72_lpit.h"
#endif

#include "frdm_mcxw72.h"

int frdm_mcxw72_bringup(void)
{
  int ret;
  int status = OK;

#ifdef CONFIG_FS_PROCFS
  ret = nx_mount(NULL, "/proc", "procfs", 0, NULL);
  if (ret < 0)
    {
      serr("ERROR: Failed to mount procfs at /proc: %d\n", ret);
      status = ret;
    }
#endif

#ifdef CONFIG_USERLED_LOWER
  ret = userled_lower_initialize("/dev/userleds");
  if (ret < 0)
    {
      serr("ERROR: userled_lower_initialize failed: %d\n", ret);
      status = ret;
    }
  else
    {
      /* Turn on D13 Green LED to indicate openvela bringup OK */

      board_userled(BOARD_LED_GREEN, true);
    }
#endif

#ifdef CONFIG_INPUT_BUTTONS_LOWER
  ret = btn_lower_initialize("/dev/buttons");
  if (ret < 0)
    {
      serr("ERROR: btn_lower_initialize failed: %d\n", ret);
      status = ret;
    }
#endif

#if defined(CONFIG_MCXW72_LPSPI1) && defined(CONFIG_MTD_M25P)
  {
    struct spi_dev_s *spi = mcxw72_lpspibus_initialize(1);
    if (spi == NULL)
      {
        serr("ERROR: Failed to initialize LPSPI1\n");
        status = -ENODEV;
      }
    else
      {
        struct mtd_dev_s *mtd = m25p_initialize(spi);
        if (mtd == NULL)
          {
            serr("ERROR: m25p_initialize failed for MX25R6435F\n");
            status = -ENODEV;
          }
        else
          {
            ret = register_mtddriver("/dev/mtd0", mtd, 0755, NULL);
            if (ret < 0)
              {
                serr("ERROR: register_mtddriver(/dev/mtd0) failed: %d\n",
                     ret);
                status = ret;
              }
#ifdef CONFIG_FRDM_MCXW72_LITTLEFS_AUTOMOUNT
            else
              {
                /* Safe mount: NEVER auto-format unless explicitly enabled */

                ret = nx_mount("/dev/mtd0", "/data", "littlefs", 0, NULL);
#ifdef CONFIG_FRDM_MCXW72_LITTLEFS_FORCEFORMAT
                if (ret < 0)
                  {
                    ret = nx_mount("/dev/mtd0", "/data", "littlefs", 0,
                                   "forceformat");
                  }
#endif
                if (ret < 0)
                  {
                    serr("WARN: LittleFS mount /data failed (%d); flash "
                         "preserved. Format explicitly via:\n"
                         "  mount -t littlefs -o forceformat /dev/mtd0 /data\n",
                         ret);
                  }
              }
#endif
          }
      }
  }
#endif

#ifdef CONFIG_MCXW72_LPI2C1
  {
    struct i2c_master_s *i2c1 = mcxw72_i2cbus_initialize(1);
    if (i2c1 == NULL)
      {
        serr("ERROR: Failed to initialize LPI2C1\n");
        status = -ENODEV;
      }
    else
      {
#ifdef CONFIG_I2C_DRIVER
        ret = i2c_register(i2c1, 1);
        if (ret < 0)
          {
            serr("ERROR: i2c_register(1) failed: %d\n", ret);
            status = ret;
          }
#endif
#ifdef CONFIG_FRDM_MCXW72_FXLS8964AF
        ret = fxls8964af_uorb_register(i2c1, 0);
        if (ret < 0)
          {
            serr("ERROR: fxls8964af_uorb_register failed: %d\n", ret);
            status = ret;
          }
#endif
      }
  }
#endif

#ifdef CONFIG_FRDM_MCXW72_ALS_PT19
  ret = als_pt19_uorb_register(0);
  if (ret < 0)
    {
      serr("ERROR: als_pt19_uorb_register failed: %d\n", ret);
      status = ret;
    }
#endif

#ifdef CONFIG_MCXW72_LPTMR0
  ret = mcxw72_lptmr_initialize("/dev/timer0", 0);
  if (ret < 0)
    {
      serr("ERROR: mcxw72_lptmr_initialize(/dev/timer0) failed: %d\n", ret);
      status = ret;
    }
#endif

#ifdef CONFIG_MCXW72_TPM0_PWM
  ret = mcxw72_tpm_pwm_initialize("/dev/pwm0", 0);
  if (ret < 0)
    {
      serr("ERROR: mcxw72_tpm_pwm_initialize(/dev/pwm0) failed: %d\n", ret);
      status = ret;
    }
#endif

#ifdef CONFIG_MCXW72_WDOG0
  ret = mcxw72_wdog_initialize("/dev/watchdog0");
  if (ret < 0)
    {
      serr("ERROR: mcxw72_wdog_initialize(/dev/watchdog0) failed: %d\n", ret);
      status = ret;
    }
#endif

#ifdef CONFIG_MCXW72_RTC
  ret = mcxw72_rtc_register(0);
  if (ret < 0)
    {
      serr("ERROR: mcxw72_rtc_register(0) failed: %d\n", ret);
      status = ret;
    }
#endif

#ifdef CONFIG_MCXW72_LPIT0
  ret = mcxw72_lpit_initialize("/dev/timer1", 0);
  if (ret < 0)
    {
      serr("ERROR: mcxw72_lpit_initialize(/dev/timer1) failed: %d\n", ret);
      status = ret;
    }
#endif

  return status;
}

#ifdef CONFIG_BOARD_LATE_INITIALIZE
void board_late_initialize(void)
{
  (void)frdm_mcxw72_bringup();
}
#endif

int board_app_initialize(uintptr_t arg)
{
  UNUSED(arg);
#ifdef CONFIG_BOARD_LATE_INITIALIZE
  return OK;
#else
  return frdm_mcxw72_bringup();
#endif
}
