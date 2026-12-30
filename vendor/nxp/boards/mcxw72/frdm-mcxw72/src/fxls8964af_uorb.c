/****************************************************************************
 * vendor/nxp/boards/mcxw72/frdm-mcxw72/src/fxls8964af_uorb.c
 *
 * openvela / NuttX uORB Sensor Lower-Half driver for NXP FXLS8964AF
 * 3-axis 12-bit accelerometer + internal temperature sensor on LPI2C1.
 ****************************************************************************/

#include <nuttx/config.h>

#include <math.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <errno.h>
#include <debug.h>

#include <nuttx/clock.h>
#include <nuttx/irq.h>
#include <nuttx/kmalloc.h>
#include <nuttx/wqueue.h>
#include <nuttx/i2c/i2c_master.h>
#include <nuttx/sensors/sensor.h>

#include "frdm_mcxw72.h"

#define FXLS_REG_TEMP_OUT     0x01u
#define FXLS_REG_OUT_X_LSB    0x04u
#define FXLS_REG_WHO_AM_I     0x13u
#define FXLS_REG_SENS_CONFIG1 0x15u
#define FXLS_REG_SENS_CONFIG3 0x17u

#define FXLS8964_WHO_AM_I_VAL 0x84u
#define FXLS_SENS_CFG1_ACTIVE 0x01u /* ACTIVE=1, FSR=+/-2g */
#define FXLS_ODR_100HZ        0x50u

#define FXLS_G_TO_MPS2        9.80665f
#define FXLS_LSB_PER_G        1024.0f
#define FXLS_DEFAULT_US       50000u /* 20 Hz default poll rate */

struct fxls8964af_dev_s
{
  struct sensor_lowerhalf_s lower;
  struct i2c_master_s      *i2c;
  struct work_s             work;
  uint32_t                  interval_us;
  uint32_t                  gen;
  uint8_t                   addr;
  volatile bool             enabled;
};

static int fxls_read_regs(struct fxls8964af_dev_s *priv, uint8_t reg,
                          uint8_t *buf, size_t len)
{
  struct i2c_msg_s msgs[2];

  msgs[0].frequency = 100000u;
  msgs[0].addr      = priv->addr;
  msgs[0].flags     = I2C_M_NOSTOP;
  msgs[0].buffer    = &reg;
  msgs[0].length    = 1;

  msgs[1].frequency = 100000u;
  msgs[1].addr      = priv->addr;
  msgs[1].flags     = I2C_M_READ;
  msgs[1].buffer    = buf;
  msgs[1].length    = len;

  return I2C_TRANSFER(priv->i2c, msgs, 2);
}

static int fxls_write_reg(struct fxls8964af_dev_s *priv, uint8_t reg,
                          uint8_t val)
{
  uint8_t tx[2] = { reg, val };
  struct i2c_msg_s msg;

  msg.frequency = 100000u;
  msg.addr      = priv->addr;
  msg.flags     = 0;
  msg.buffer    = tx;
  msg.length    = 2;

  return I2C_TRANSFER(priv->i2c, &msg, 1);
}

static int16_t fxls_sign_extend_12(uint8_t lsb, uint8_t msb)
{
  uint16_t raw = (uint16_t)lsb | ((uint16_t)msb << 8);
  if ((raw & 0x0800u) != 0u)
    {
      raw |= 0xF000u;
    }
  return (int16_t)raw;
}

static void fxls_worker(void *arg)
{
  struct fxls8964af_dev_s *priv = (struct fxls8964af_dev_s *)arg;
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
      work_queue(LPWORK, &priv->work, fxls_worker, priv, delay);
    }
  up_irq_restore(flags);
}

static int fxls_activate(struct sensor_lowerhalf_s *lower,
                         struct file *filep, bool enable)
{
  struct fxls8964af_dev_s *priv = (struct fxls8964af_dev_s *)lower;
  irqstate_t flags;
  int ret;
  UNUSED(filep);

  if (enable)
    {
      ret = fxls_write_reg(priv, FXLS_REG_SENS_CONFIG1, 0x00u);
      if (ret < 0)
        {
          return ret;
        }
      ret = fxls_write_reg(priv, FXLS_REG_SENS_CONFIG3, FXLS_ODR_100HZ);
      if (ret < 0)
        {
          return ret;
        }
      ret = fxls_write_reg(priv, FXLS_REG_SENS_CONFIG1, FXLS_SENS_CFG1_ACTIVE);
      if (ret < 0)
        {
          return ret;
        }

      flags = up_irq_save();
      priv->enabled = true;
      priv->gen++;
      work_queue(LPWORK, &priv->work, fxls_worker, priv, 1);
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

      ret = fxls_write_reg(priv, FXLS_REG_SENS_CONFIG1, 0x00u);
      if (ret < 0)
        {
          return ret;
        }
    }

  return OK;
}

static int fxls_set_interval(struct sensor_lowerhalf_s *lower,
                             struct file *filep, uint32_t *period_us)
{
  struct fxls8964af_dev_s *priv = (struct fxls8964af_dev_s *)lower;
  UNUSED(filep);

  if (*period_us < 10000u)
    {
      *period_us = 10000u;
    }

  priv->interval_us = *period_us;
  return OK;
}

static int fxls_fetch(struct sensor_lowerhalf_s *lower,
                      struct file *filep, char *buffer, size_t buflen)
{
  struct fxls8964af_dev_s *priv = (struct fxls8964af_dev_s *)lower;
  struct sensor_accel data;
  uint8_t xyz[6] = { 0 };
  uint8_t raw_tmp = 0;
  int ret;
  int tmp_ret;
  UNUSED(filep);

  if (buflen < sizeof(data))
    {
      return -EINVAL;
    }

  ret = fxls_read_regs(priv, FXLS_REG_OUT_X_LSB, xyz, sizeof(xyz));
  if (ret < 0)
    {
      return ret;
    }

  tmp_ret = fxls_read_regs(priv, FXLS_REG_TEMP_OUT, &raw_tmp, 1u);

  int16_t rx = fxls_sign_extend_12(xyz[0], xyz[1]);
  int16_t ry = fxls_sign_extend_12(xyz[2], xyz[3]);
  int16_t rz = fxls_sign_extend_12(xyz[4], xyz[5]);

  memset(&data, 0, sizeof(data));
  data.timestamp   = sensor_get_timestamp();
  data.x           = ((float)rx * FXLS_G_TO_MPS2) / FXLS_LSB_PER_G;
  data.y           = ((float)ry * FXLS_G_TO_MPS2) / FXLS_LSB_PER_G;
  data.z           = ((float)rz * FXLS_G_TO_MPS2) / FXLS_LSB_PER_G;
  data.temperature = (tmp_ret == OK) ? (25.0f + (float)(int8_t)raw_tmp) : NAN;
  data.status      = 0;

  memcpy(buffer, &data, sizeof(data));
  return sizeof(data);
}

static const struct sensor_ops_s g_fxls_ops =
{
  .activate     = fxls_activate,
  .set_interval = fxls_set_interval,
  .fetch        = fxls_fetch,
};

int fxls8964af_uorb_register(struct i2c_master_s *i2c, int devno)
{
  static const uint8_t addrs[] = { 0x19u, 0x18u };
  struct fxls8964af_dev_s *priv;
  uint8_t who = 0;
  bool found = false;
  size_t i;
  int ret;

  if (i2c == NULL)
    {
      return -EINVAL;
    }

  priv = kmm_zalloc(sizeof(*priv));
  if (priv == NULL)
    {
      return -ENOMEM;
    }

  priv->i2c         = i2c;
  priv->interval_us = FXLS_DEFAULT_US;

  for (i = 0; i < sizeof(addrs); i++)
    {
      priv->addr = addrs[i];
      if (fxls_read_regs(priv, FXLS_REG_WHO_AM_I, &who, 1u) == OK &&
          who == FXLS8964_WHO_AM_I_VAL)
        {
          found = true;
          break;
        }
    }

  if (!found)
    {
      serr("ERROR: FXLS8964AF not found (last WHO_AM_I=0x%02x)\n", who);
      kmm_free(priv);
      return -ENODEV;
    }

  /* Verify initial configuration writes succeed before registering uORB node */

  ret = fxls_write_reg(priv, FXLS_REG_SENS_CONFIG1, 0x00u);
  if (ret == OK)
    {
      ret = fxls_write_reg(priv, FXLS_REG_SENS_CONFIG3, FXLS_ODR_100HZ);
    }
  if (ret == OK)
    {
      ret = fxls_write_reg(priv, FXLS_REG_SENS_CONFIG1, FXLS_SENS_CFG1_ACTIVE);
    }
  if (ret < 0)
    {
      serr("ERROR: FXLS8964AF initial config failed: %d\n", ret);
      kmm_free(priv);
      return ret;
    }

  priv->lower.type    = SENSOR_TYPE_ACCELEROMETER;
  priv->lower.nbuffer = 1;
  priv->lower.ops     = &g_fxls_ops;

  ret = sensor_register(&priv->lower, devno);
  if (ret < 0)
    {
      serr("ERROR: sensor_register(accel%d) failed: %d\n", devno, ret);
      kmm_free(priv);
      return ret;
    }

  return OK;
}
