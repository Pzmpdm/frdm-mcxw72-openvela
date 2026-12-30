/****************************************************************************
 * vendor/nxp/boards/mcxw72/frdm-mcxw72/src/als_pt19_uorb.c
 *
 * openvela / NuttX uORB Sensor Lower-Half driver for ALS-PT19 ambient light
 * sensor on LPADC0 (PTD3 / ADC0_B6 / Channel 2 Side B).
 *
 * Note: The raw 16-bit ADC -> lux conversion below is an uncalibrated linear
 * approximation (0..65535 -> 0..1000 lux) intended for functional bring-up;
 * calibrate against a reference lux meter for quantitative photometry.
 ****************************************************************************/

#include <nuttx/config.h>

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <errno.h>
#include <debug.h>

#include <nuttx/clock.h>
#include <nuttx/irq.h>
#include <nuttx/kmalloc.h>
#include <nuttx/wqueue.h>
#include <nuttx/sensors/sensor.h>

#include "mcxw72_lpadc.h"
#include "frdm_mcxw72.h"

#define ALS_DEFAULT_US 50000u /* 20 Hz default poll rate */

struct als_pt19_dev_s
{
  struct sensor_lowerhalf_s lower;
  struct work_s             work;
  uint32_t                  interval_us;
  uint32_t                  gen;
  volatile bool             enabled;
};

static void als_worker(void *arg)
{
  struct als_pt19_dev_s *priv = (struct als_pt19_dev_s *)arg;
  irqstate_t flags;
  uint32_t my_gen;
  bool active;

  flags  = up_irq_save();
  active = priv->enabled;
  my_gen = priv->gen;
  up_irq_restore(flags);

  if (!active)
    {
      return;
    }

  if (priv->lower.notify_event != NULL)
    {
      priv->lower.notify_event(priv->lower.priv);
    }

  flags = up_irq_save();
  if (priv->enabled && priv->gen == my_gen)
    {
      clock_t delay = USEC2TICK(priv->interval_us);
      if (delay < 1)
        {
          delay = 1;
        }
      work_queue(LPWORK, &priv->work, als_worker, priv, delay);
    }
  up_irq_restore(flags);
}

static int als_activate(struct sensor_lowerhalf_s *lower,
                        struct file *filep, bool enable)
{
  struct als_pt19_dev_s *priv = (struct als_pt19_dev_s *)lower;
  irqstate_t flags;
  UNUSED(filep);

  if (enable)
    {
      flags = up_irq_save();
      priv->enabled = true;
      priv->gen++;
      work_queue(LPWORK, &priv->work, als_worker, priv, 1);
      up_irq_restore(flags);
    }
  else
    {
      /* Use non-blocking work_cancel + generation counter to avoid AB-BA
       * deadlock with sensor upper-half lock held during sensor_close(). */

      flags = up_irq_save();
      priv->enabled = false;
      priv->gen++;
      work_cancel(LPWORK, &priv->work);
      up_irq_restore(flags);
    }

  return OK;
}

static int als_set_interval(struct sensor_lowerhalf_s *lower,
                            struct file *filep, uint32_t *period_us)
{
  struct als_pt19_dev_s *priv = (struct als_pt19_dev_s *)lower;
  UNUSED(filep);

  if (*period_us < 10000u)
    {
      *period_us = 10000u;
    }

  priv->interval_us = *period_us;
  return OK;
}

static int als_fetch(struct sensor_lowerhalf_s *lower,
                     struct file *filep, char *buffer, size_t buflen)
{
  struct sensor_light data;
  uint16_t raw = 0;
  int ret;
  UNUSED(lower);
  UNUSED(filep);

  if (buflen < sizeof(data))
    {
      return -EINVAL;
    }

  ret = mcxw72_lpadc0_read_ch2b(&raw);
  if (ret < 0)
    {
      return ret;
    }

  /* Uncalibrated linear approximation: 0..65535 -> 0..1000 lux */

  memset(&data, 0, sizeof(data));
  data.timestamp = sensor_get_timestamp();
  data.light     = ((float)raw * 1000.0f) / 65535.0f;
  data.ir        = 0.0f;

  memcpy(buffer, &data, sizeof(data));
  return sizeof(data);
}

static const struct sensor_ops_s g_als_ops =
{
  .activate     = als_activate,
  .set_interval = als_set_interval,
  .fetch        = als_fetch,
};

int als_pt19_uorb_register(int devno)
{
  struct als_pt19_dev_s *priv;
  int ret;

  ret = mcxw72_lpadc0_init();
  if (ret < 0)
    {
      return ret;
    }

  priv = kmm_zalloc(sizeof(*priv));
  if (priv == NULL)
    {
      return -ENOMEM;
    }

  priv->lower.type    = SENSOR_TYPE_LIGHT;
  priv->lower.nbuffer = 1;
  priv->lower.ops     = &g_als_ops;
  priv->interval_us   = ALS_DEFAULT_US;

  ret = sensor_register(&priv->lower, devno);
  if (ret < 0)
    {
      serr("ERROR: sensor_register(light%d) failed: %d\n", devno, ret);
      kmm_free(priv);
      return ret;
    }

  return OK;
}
