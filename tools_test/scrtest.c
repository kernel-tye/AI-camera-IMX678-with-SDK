/* scrtest: ST7796S 1-lane DSI 屏的独立排查工具(不依赖 sample_venc, 只用 /dev/ot_mipi_tx).
 * 用法: scrtest [swap] [init0|init1|noinit] [noenable]
 *   lane=N   数据放到物理数据线 N(0-3), 默认 0
 *   swap     该数据线的 P/N 对调(驱动只支持数据线对调, 时钟线不能)
 *   init0    发商家原版初始化; init1 发 F0 C3/96 解锁版(默认); noinit 只读不初始化
 *   b6=XX    初始化后再写 DFC(B6h) 第 1 参数(十六进制), 试视频模式需要的 RM/BYPASS/RCM
 *   vm=N     视频传输方式 0 burst(默认) 1 非突发同步脉冲 2 非突发同步事件
 *   b5=VFP,VBP,HBP  初始化里写 BPC(B5h) 消隐参数(十进制)
 *   peek     不复位不初始化, 只读 05/0A-0F(看视频模式下的 DSI 错误计数等)再切回视频
 *   noenable 结束时不切回视频模式(屏停在命令模式, 方便反复读)
 * 流程: DISABLE -> SET_DEV_CFG -> (PN swap) -> LP 模式读 ID -> 软复位 -> 初始化 -> 再读 -> ENABLE.
 * sample_venc 的 VO 要开着(屏幕功能 en=1), ENABLE 之后才有画面. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#define LANE_MAX_NUM 4
#define MIPI_LANE_NUM_PER_DEV 4
#include "ot_mipi_tx.h"

static int g_fd;

static int wr(unsigned short dt, unsigned short size, const unsigned char *cmd, int us)
{
    cmd_info_t c;
    int r;
    memset(&c, 0, sizeof(c));
    c.devno = 0; c.work_mode = MIPI_TX_WORK_MODE_LP; c.lp_clk_en = 0;
    c.data_type = dt; c.cmd_size = size; c.cmd = cmd;
    r = ioctl(g_fd, OT_MIPI_TX_SET_CMD, &c);
    if (r) { printf("  写 dt=%02x size/param=%04x 失败 %d\n", dt, size, r); }
    if (us) { usleep(us); }
    return r;
}
#define S0(x, us)    wr(0x05, (x), NULL, us)                       /* DCS short 无参数 */
#define S1(x, p, us) wr(0x15, (unsigned short)(((p) << 8) | (x)), NULL, us)
#define L(a, us)     wr(0x39, sizeof(a), a, us)

static int rd(unsigned char dcs, int n, unsigned char *out, int lpclk)
{
    get_cmd_info_t g;
    memset(&g, 0, sizeof(g));
    g.devno = 0; g.work_mode = MIPI_TX_WORK_MODE_LP; g.lp_clk_en = (unsigned char)lpclk;
    g.data_type = 0x06; g.data_param = dcs; g.get_data_size = (unsigned short)n; g.get_data = out;
    return ioctl(g_fd, OT_MIPI_TX_GET_CMD, &g);
}

static void probe(const char *tag)
{
    static const unsigned char regs[] = { 0x0A, 0x0C, 0xDA, 0xDB, 0xDC };
    unsigned char v[8];
    int i, ok = 0;
    printf("[%s]\n", tag);
    for (i = 0; i < (int)sizeof(regs); i++) {
        memset(v, 0, sizeof(v));
        if (rd(regs[i], 1, v, 0) == 0) { printf("  reg %02X = %02X\n", regs[i], v[0]); ok++; }
        else { printf("  reg %02X 读不到\n", regs[i]); }
    }
    memset(v, 0, sizeof(v));
    if (rd(0x04, 3, v, 0) == 0) { printf("  ID(04) = %02X %02X %02X\n", v[0], v[1], v[2]); ok++; }
    else { printf("  ID(04) 读不到\n"); }
    printf("  => %d/6 读到\n", ok);
}

static const unsigned char f0v[] = { 0xF0, 0x55, 0xAA, 0x52, 0x08, 0x00 };
static const unsigned char b1[]  = { 0xB1, 0xFB, 0x00 };
static const unsigned char e8[]  = { 0xE8, 0x40, 0x82, 0x07, 0x18, 0x27, 0x0A, 0xB6, 0x33 };
static const unsigned char e0[]  = { 0xE0, 0xF0, 0x07, 0x11, 0x14, 0x16, 0x0C, 0x42, 0x55, 0x50, 0x0B, 0x16, 0x16, 0x20, 0x23 };
static const unsigned char e1[]  = { 0xE1, 0xF0, 0x06, 0x11, 0x13, 0x14, 0x1C, 0x42, 0x54, 0x51, 0x0B, 0x16, 0x15, 0x20, 0x22 };

static int g_b6 = -1, g_b5[3] = { -1, -1, -1 };
static void init_seq(int unlock)
{
    if (unlock) { S1(0xF0, 0xC3, 1000); S1(0xF0, 0x96, 1000); } else { L(f0v, 1000); }
    L(b1, 1000);
    S1(0x36, 0x40, 1000);
    S1(0x3A, 0x77, 1000);
    S1(0xB4, 0x01, 1000);
    L(e8, 1000);
    S1(0xC2, 0xA7, 1000);
    S1(0xC5, 0x0B, 1000);
    L(e0, 1000);
    L(e1, 1000);
    if (g_b6 >= 0) {
        /* DFC(B6h) 第 1 参数: bit7 BYPASS, bit6 RCM(1=SYNC), bit5 RM(1=RGB 接口写 GRAM). 上电默认 80h = 系统接口(命令模式).
         * 放在 SLPOUT 之前, 解锁状态下写 */
        static unsigned char b6c[4] = { 0xB6, 0x80, 0x02, 0x3B };
        b6c[1] = (unsigned char)g_b6;
        if (!unlock) { S1(0xF0, 0xC3, 1000); S1(0xF0, 0x96, 1000); }
        L(b6c, 1000);
        if (!unlock) { S1(0xF0, 0x3C, 1000); S1(0xF0, 0x69, 1000); }
        printf("B6 = %02X 02 3B\n", g_b6);
    }
    if (g_b5[0] >= 0) {
        /* BPC(B5h): VFP, VBP, 00, HBP —— SYNC 模式(RCM=1)下屏靠它找有效画面, 要和 mipi_tx 的时序一致 */
        static unsigned char b5c[5] = { 0xB5, 0x02, 0x02, 0x00, 0x04 };
        b5c[1] = (unsigned char)g_b5[0]; b5c[2] = (unsigned char)g_b5[1]; b5c[4] = (unsigned char)g_b5[2];
        if (!unlock) { S1(0xF0, 0xC3, 1000); S1(0xF0, 0x96, 1000); }
        L(b5c, 1000);
        if (!unlock) { S1(0xF0, 0x3C, 1000); S1(0xF0, 0x69, 1000); }
        printf("B5 = VFP %d VBP %d HBP %d\n", g_b5[0], g_b5[1], g_b5[2]);
    }
    if (unlock) { S1(0xF0, 0x3C, 1000); S1(0xF0, 0x69, 1000); }
    S0(0x11, 120000);
    S0(0x29, 20000);
}

int main(int argc, char **argv)
{
    combo_dev_cfg_t cfg;
    int i, swap = 0, init = 1, enable = 1, r, lane = 0, peek = 0, vm = 0;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "swap")) { swap = 1; }
        else if (!strcmp(argv[i], "init0")) { init = 0; }
        else if (!strcmp(argv[i], "init1")) { init = 1; }
        else if (!strcmp(argv[i], "noinit")) { init = -1; }
        else if (!strcmp(argv[i], "noenable")) { enable = 0; }
        else if (!strcmp(argv[i], "peek")) { peek = 1; }
        else if (!strncmp(argv[i], "b5=", 3)) { sscanf(argv[i] + 3, "%d,%d,%d", &g_b5[0], &g_b5[1], &g_b5[2]); }
        else if (!strncmp(argv[i], "vm=", 3)) { vm = atoi(argv[i] + 3); }
        else if (!strncmp(argv[i], "b6=", 3)) { g_b6 = (int)strtol(argv[i] + 3, 0, 16); }
        else if (!strncmp(argv[i], "lane=", 5)) { lane = atoi(argv[i] + 5); }
    }
    g_fd = open("/dev/ot_mipi_tx", O_RDONLY);
    if (g_fd < 0) { perror("open /dev/ot_mipi_tx"); return 1; }

    memset(&cfg, 0, sizeof(cfg));
    cfg.devno = 0;
    cfg.lane_id[0] = -1; cfg.lane_id[1] = -1; cfg.lane_id[2] = -1; cfg.lane_id[3] = -1;
    cfg.lane_id[lane & 3] = 0;  /* 数据放到第 lane 个物理数据线上 */
    printf("lane_id = {%d,%d,%d,%d}\n", cfg.lane_id[0], cfg.lane_id[1], cfg.lane_id[2], cfg.lane_id[3]);
    cfg.out_mode = OUT_MODE_DSI_VIDEO;
    cfg.video_mode = (video_mode_t)vm;   /* 0 burst, 1 non-burst sync pulses, 2 non-burst sync events */
    printf("video_mode = %d\n", vm);
    cfg.out_format = OUT_FORMAT_RGB_24BIT;
    cfg.sync_info.hact = 320; cfg.sync_info.hbp = 60; cfg.sync_info.hfp = 120; cfg.sync_info.hpw = 2;
    cfg.sync_info.vact = 480; cfg.sync_info.vbp = 20; cfg.sync_info.vfp = 10; cfg.sync_info.vpw = 2;
    cfg.phy_data_rate = 550;
    cfg.pixel_clk = 15421;
    cfg.clklane_continue_mode = MIPI_TX_CLK_LANE_CONTINUE;

    r = ioctl(g_fd, OT_MIPI_TX_DISABLE, NULL);
    printf("disable %d\n", r);
    r = ioctl(g_fd, OT_MIPI_TX_SET_DEV_CFG, &cfg);
    printf("set_dev_cfg %d\n", r);
    if (swap) {
        combo_dev_pn_swap_t s;
        memset(&s, 0, sizeof(s));
        s.devno = 0; s.pn_swap[lane & 3] = 1;
        r = ioctl(g_fd, OT_MIPI_TX_SET_PN_SWAP, &s);
        printf("pn_swap lane0 %d\n", r);
    }
    usleep(20000);
    if (peek) {
        /* 不复位不初始化: 看屏在视频模式下攒的状态. 05=DSI 错误计数 0D=图像模式 0E=信号模式 0F=自诊断 */
        static const unsigned char pr[] = { 0x05, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F };
        unsigned char v[2];
        for (i = 0; i < (int)sizeof(pr); i++) {
            v[0] = 0;
            if (rd(pr[i], 1, v, 0) == 0) { printf("  reg %02X = %02X\n", pr[i], v[0]); } else { printf("  reg %02X 读不到\n", pr[i]); }
        }
        r = ioctl(g_fd, OT_MIPI_TX_ENABLE, NULL);
        printf("enable %d\n", r);
        close(g_fd);
        return 0;
    }
    probe("初始化前");
    S0(0x01, 150000);
    probe("软复位后");
    if (init >= 0) {
        printf("发初始化 %s\n", init ? "解锁版(F0 C3/96)" : "商家原版");
        init_seq(init);
        probe("初始化后");
    }
    if (enable) {
        r = ioctl(g_fd, OT_MIPI_TX_ENABLE, NULL);
        printf("enable %d (切回视频模式)\n", r);
    }
    close(g_fd);
    return 0;
}
