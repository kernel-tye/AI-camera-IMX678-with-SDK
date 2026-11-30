/*
  Copyright (c), 2001-2024, Shenshu Tech. Co., Ltd.
 */

#ifndef IMX678_CMOS_H
#define IMX678_CMOS_H

#include "ot_common.h"
#include "ot_common_isp.h"
#include "ot_common_video.h"
#include "ot_sns_ctrl.h"
#include "ot_type.h"

#ifdef __cplusplus
#if __cplusplus
extern "C" {
#endif
#endif

#define IMX678_I2C_ADDR    0x34
#define IMX678_ADDR_BYTE   2
#define IMX678_DATA_BYTE   1
#define imx678_sensor_get_ctx(pipe, ctx)   ((ctx) = imx678_get_ctx(pipe))

#define IMX678_FULL_LINES_MAX 0xFFFFF

#define IMX678_INCREASE_LINES  1  /* make real fps less than stand fps because NVR require */
/* 这块板 INCK=74.25MHz, HMAX=1100(0x302c/d) -> 一行 14.81us. 30fps 要 VMAX=2250 (74.25M/1100/2250=30).
 * 原来照抄的 3300 是按另一种 HMAX 算的, 实际只有 20.4fps(11-29 VI 实测 20). AE 会按这个值覆写 VMAX 寄存器. */
#define IMX678_VMAX_4K2K_LINEAR    (2250 + IMX678_INCREASE_LINES)

typedef enum {
    IMX678_SENSOR_8M_30FPS_LINEAR_MODE = 0,
    IMX678_MODE_BUTT
} imx678_res_mode;

typedef struct {
    td_u32      ver_lines;
    td_u32      max_ver_lines;
    td_float    max_fps;
    td_float    min_fps;
    td_u32      width;
    td_u32      height;
    td_u8       sns_mode;
    ot_wdr_mode wdr_mode;
    const char *mode_name;
} imx678_video_mode_tbl;

ot_isp_sns_state *imx678_get_ctx(ot_vi_pipe vi_pipe);
ot_isp_sns_commbus *imx678_get_bus_info(ot_vi_pipe vi_pipe);

td_void imx678_init(ot_vi_pipe vi_pipe);
td_void imx678_exit(ot_vi_pipe vi_pipe);
td_void imx678_standby(ot_vi_pipe vi_pipe);
td_void imx678_restart(ot_vi_pipe vi_pipe);
td_s32  imx678_write_register(ot_vi_pipe vi_pipe, td_u32 addr, td_u32 data);
td_s32  imx678_read_register(ot_vi_pipe vi_pipe, td_u32 addr);
td_void imx678_blc_clamp(ot_vi_pipe vi_pipe, ot_isp_sns_blc_clamp blc_clamp);
td_void imx678_set_blc_clamp_value(ot_vi_pipe vi_pipe, td_bool clamp_en);

#ifdef __cplusplus
#if __cplusplus
}
#endif
#endif /* End of #ifdef __cplusplus */
#endif /* IMX678_CMOS_H */

