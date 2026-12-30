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

#include "frdm_mcxw72.h"

int frdm_mcxw72_bringup(void)
{
  int ret = OK;

#ifdef CONFIG_FS_PROCFS
  ret = nx_mount(NULL, "/proc", "procfs", 0, NULL);
  if (ret < 0)
    {
      serr("ERROR: Failed to mount procfs at /proc: %d\n", ret);
    }
#endif

#ifdef CONFIG_USERLED_LOWER
  ret = userled_lower_initialize("/dev/userleds");
  if (ret < 0)
    {
      serr("ERROR: userled_lower_initialize failed: %d\n", ret);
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
    }
#endif

#if defined(CONFIG_MCXW72_LPSPI1) && defined(CONFIG_MTD_M25P)
  {
    struct spi_dev_s *spi = mcxw72_lpspibus_initialize(1);
    if (spi == NULL)
      {
        serr("ERROR: Failed to initialize LPSPI1\n");
      }
    else
      {
        struct mtd_dev_s *mtd = m25p_initialize(spi);
        if (mtd == NULL)
          {
            serr("ERROR: m25p_initialize failed for MX25R6435F\n");
          }
        else
          {
            ret = register_mtddriver("/dev/mtd0", mtd, 0755, NULL);
            if (ret < 0)
              {
                serr("ERROR: register_mtddriver(/dev/mtd0) failed: %d\n",
                     ret);
              }
#ifdef CONFIG_FRDM_MCXW72_LITTLEFS_AUTOMOUNT
            else
              {
                ret = nx_mount("/dev/mtd0", "/data", "littlefs", 0, NULL);
                if (ret < 0)
                  {
                    /* Format blank flash on first boot */

                    ret = nx_mount("/dev/mtd0", "/data", "littlefs", 0,
                                   "forceformat");
                  }

                if (ret < 0)
                  {
                    serr("ERROR: Failed to mount LittleFS at /data: %d\n",
                         ret);
                  }
              }
#endif
          }
      }
  }
#endif

  return OK;
}

#ifdef CONFIG_BOARD_LATE_INITIALIZE
void board_late_initialize(void)
{
  frdm_mcxw72_bringup();
}
#endif

int board_app_initialize(uintptr_t arg)
{
#ifdef CONFIG_BOARD_LATE_INITIALIZE
  return OK;
#else
  return frdm_mcxw72_bringup();
#endif
}
