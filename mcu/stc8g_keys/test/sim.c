/* 单片机固件逻辑测试: 在 PC 上把 main.c 整个编进来, 用假的时间/按键/电池/相机跑各种开关机场景.
 * 编译运行: make test   (在 mcu/stc8g_keys 目录下)
 * 测的是状态机和寄存器逻辑, 不测真实外设 (I2C 波形、ADC 精度、掉电电流要上板子测). */
#include <stdio.h>
#include <string.h>
#include <ucontext.h>
#include "host_shim.h"

volatile unsigned char P1, P3, P5, P1M1, P1M0, P3M1, P3M0, P5M1, P5M0, P_SW2, AUXR, TMOD, TL0, TH0;
volatile unsigned char TR0, ET0, EA, PCON, WKTCL, WKTCH, ADC_CONTR, ADC_RES, ADC_RESL, ADCCFG, ADCTIM;
volatile unsigned char P3_6 = 1, P3_7 = 1;
volatile unsigned char P1_0 = 1, P1_1 = 1, P1_6, P3_2, P3_3, P3_5, P5_4, P5_5;
volatile unsigned char P_SW1, SCON, SBUF, RI, TI, ES, TR1, TL1, TH1;
volatile unsigned char IAP_CONTR;
volatile unsigned char I2CCFG, I2CMSCR, I2CMSST, I2CSLCR, I2CSLST, I2CSLADR, I2CTXD, I2CRXD;

#define main fw_main
#include "../main.c"
#undef main

/* ---------- 模拟环境 ---------- */
static unsigned long t;                    /* ms */
static unsigned long t_end;
static ucontext_t ctx_main, ctx_fw;
static char fw_stack[256 * 1024];
static int fw_started;
static int full_on[8][2], n_full;          /* 全按的按住区间 [起, 止) */
static int half_on[8][2], n_half;
static int vbat_true, bgv_true;
static int vbat_step_t, vbat_step_v;       /* 某时刻起电池变成这个电压 */
static int cam_present, cam_boot_ms, cam_ack, cam_ack_delay;
static int cam_self_off_t;                 /* 相机自己要关机的时刻, 0 = 不 */
static unsigned long cam_t0, ack_t0;
static unsigned long rise[8], fall[8]; static int n_rise, n_fall;
static unsigned char last_pwr;
static unsigned long ledb_toggles_win[2]; static int ledb_toggles; static unsigned char last_ledb = 1;
static int max_cnt04_at_power_on;

static int in(int (*iv)[2], int n, unsigned long tt)
{
    int i;
    for (i = 0; i < n; i++) { if (tt >= (unsigned long)iv[i][0] && tt < (unsigned long)iv[i][1]) { return 1; } }
    return 0;
}

static void step(void)
{
    int v = (vbat_step_t && t >= (unsigned long)vbat_step_t) ? vbat_step_v : vbat_true;
    (void)v;
    P1_0 = !in(full_on, n_full, t);
    P1_1 = !in(half_on, n_half, t);
    /* 相机: 12V 开且 I2C 开了以后, 过 cam_boot_ms 开始每 20ms 轮询一次 */
    if (P3_5 && I2CCFG == 0x81) {
        if (!cam_t0) { cam_t0 = t; }
        if (cam_present && t - cam_t0 >= (unsigned long)cam_boot_ms && t % 20 == 0) {
            cam_seen = 1;
            if ((reg[0x19] & 1) && cam_ack) {
                if (!ack_t0) { ack_t0 = t; }
                if (t - ack_t0 >= (unsigned long)cam_ack_delay) { reg[0x1A] = 0xA5; }
            }
        }
        if (cam_self_off_t && t == (unsigned long)cam_self_off_t) { reg[0x1A] = 0xA5; }
    } else { cam_t0 = 0; ack_t0 = 0; }
    if (P3_5 != last_pwr) {
        if (P3_5) { rise[n_rise++] = t; } else { fall[n_fall++] = t; }
        last_pwr = P3_5;
    }
    if (P5_5 != last_ledb) {
        if (t >= ledb_toggles_win[0] && t < ledb_toggles_win[1]) { ledb_toggles++; }
        last_ledb = P5_5;
    }
    if (t >= t_end) { swapcontext(&ctx_fw, &ctx_main); }   /* 暂停固件, 回到测试 */
}

void host_tick(void)  { t += 1;  step(); tick = 1; }
void host_sleep(void) { step(); t += 50; step(); }   /* 先在睡前记录一次, 免得断电时刻被记晚 50ms */
void host_adc(void)
{
    int v = (vbat_step_t && t >= (unsigned long)vbat_step_t) ? vbat_step_v : vbat_true;
    unsigned int res = (unsigned int)((bgv_true * 1023L + v / 2) / v);
    ADC_RES = res >> 8; ADC_RESL = res & 0xFF;
    ADC_CONTR |= 0x20;
}

static void reset_all(void)
{
    t = 0; n_full = n_half = 0; vbat_true = 3800; bgv_true = 1190; vbat_step_t = 0;
    cam_present = 1; cam_boot_ms = 5000; cam_ack = 1; cam_ack_delay = 2000; cam_self_off_t = 0;
    cam_t0 = ack_t0 = 0; n_rise = n_fall = 0; last_pwr = 0; ledb_toggles = 0; last_ledb = 1;
    ledb_toggles_win[0] = ledb_toggles_win[1] = 0;
    P1_0 = P1_1 = 1; P3_5 = 0; P3_6 = 1; P3_7 = 1; P5_4 = P5_5 = 1; I2CCFG = 0;
    /* 真芯片上电 RAM 会被清零, 这里手动清 */
    memset((void *)reg, 0, sizeof(reg)); memset(key_cnt, 0, sizeof(key_cnt)); memset(led_pulse, 0, sizeof(led_pulse));
    key_stable = 0; ms = 0; state = 0; st_ms = 0; full_hold_ms = 0; vbat = 0; low_s = cut_s = 0; cam_seen = 0; tick = 0;
    bgv_save[0] = 1190 >> 8; bgv_save[1] = 1190 & 0xFF;
    max_cnt04_at_power_on = 0; IAP_CONTR = 0; isp_arm_ms = 0;
    fw_started = 0;                         /* 下一次 run() 从上电开始 */
}

static void fw_entry(void) { fw_main(); }
/* 让固件一直跑到模拟时间 until 再暂停; 同一个场景里多次调用是接着跑, 不是重启 */
static void run(unsigned long until)
{
    t_end = until;
    if (!fw_started) {
        getcontext(&ctx_fw);
        ctx_fw.uc_stack.ss_sp = fw_stack; ctx_fw.uc_stack.ss_size = sizeof(fw_stack); ctx_fw.uc_link = &ctx_main;
        makecontext(&ctx_fw, fw_entry, 0);
        fw_started = 1;
    }
    swapcontext(&ctx_main, &ctx_fw);
}

static int fails, checks;
#define CHECK(cond, ...) do { checks++; if (cond) { printf("  ok   "); } else { printf("  FAIL "); fails++; } printf(__VA_ARGS__); printf("\n"); } while (0)
#define NEAR(x, lo, hi) ((x) >= (lo) && (x) <= (hi))

static void press_full(int a, int b) { full_on[n_full][0] = a; full_on[n_full][1] = b; n_full++; }
static void press_half(int a, int b) { half_on[n_half][0] = a; half_on[n_half][1] = b; n_half++; }

int main(void)
{
    unsigned int v;

    printf("S1 短按 1 秒: 不开机\n");
    reset_all(); press_full(1000, 2000); run(5000);
    CHECK(n_rise == 0, "12V 没开 (rise=%d)", n_rise);

    printf("S2 按住 1.7 秒开机 + 正常拍照/半按\n");
    reset_all(); press_full(1000, 2700); press_full(12000, 12100); press_half(13000, 13100);
    run(2400); CHECK(n_rise == 0, "1.4 秒时还没开");
    run(2700); CHECK(n_rise == 1 && NEAR(rise[0], 2500, 2560), "按满 1.5 秒开 12V (t=%lu)", rise[0]);
    CHECK(reg[0x04] == 0, "开机那一下不算拍照 (全按次数=%d)", reg[0x04]);
    run(rise[0] + 199); CHECK(I2CCFG == 0, "开 12V 后 200ms 内 I2C 还关着");
    run(rise[0] + 201); CHECK(I2CCFG == 0x81, "200ms 后 I2C 打开");
    run(8000); CHECK(state == ST_ON && cam_seen, "相机来读寄存器后进入 ON (state=%d)", state);
    CHECK(P5_5 == 0, "电源灯常亮 (灯 B=0)");
    run(12060); CHECK(reg[0x02] == 0x02, "按着全按时 0x02=0x02 (实际 0x%02X)", reg[0x02]);
    run(12500); CHECK(reg[0x04] == 1, "全按次数 +1 (=%d)", reg[0x04]);
    run(13500); CHECK(reg[0x03] == 1, "半按次数 +1 (=%d)", reg[0x03]);
    run(15000); v = (reg[0x1B] << 8) | reg[0x1C];
    CHECK(NEAR(v, 3785, 3815), "电池电压寄存器 %u mV (真值 3800)", v);
    CHECK(n_fall == 0 && P3_5 == 1, "一直开着");

    printf("S3 开着按住 3 秒 → 请求关机 → 相机 2 秒后回应 → 0.5 秒后断电\n");
    reset_all(); press_full(1000, 2700); press_full(10000, 13500); ledb_toggles_win[0] = 13050; ledb_toggles_win[1] = 15000;
    run(12990); CHECK(!(reg[0x19] & 1), "3 秒前不请求");
    run(13030); CHECK((reg[0x19] & 0x07) == 0x01, "按满 3 秒 (含 20ms 消抖) 请求关机 (0x19=0x%02X)", reg[0x19]);
    run(18000); CHECK(n_fall == 1 && NEAR(fall[0], 15500, 15580), "相机回应后 0.5 秒断电 (t=%lu)", n_fall ? fall[0] : 0);
    CHECK(ledb_toggles >= 12, "等关机时灯 B 快闪 (翻转 %d 次)", ledb_toggles);
    CHECK(I2CCFG == 0 && P5_5 == 1 && P5_4 == 1, "断电后 I2C 关、灯灭");

    printf("S4 相机不回应 → 15 秒超时断电\n");
    reset_all(); cam_ack = 0; press_full(1000, 2700); press_full(10000, 13200);
    run(27900); CHECK(n_fall == 0, "15 秒内不断");
    run(29000); CHECK(n_fall == 1 && NEAR(fall[0], 27990, 28020), "15 秒超时断电 (t=%lu)", n_fall ? fall[0] : 0);

    printf("S5 按住 10 秒强制断电, 松开前不会再开机, 再按 1.5 秒能开\n");
    reset_all(); cam_ack = 0; press_full(1000, 2700); press_full(10000, 23000); press_full(26000, 27700);
    run(23000); CHECK(n_fall == 1 && NEAR(fall[0], 19990, 20030), "按满 10 秒断电 (t=%lu)", n_fall ? fall[0] : 0);
    CHECK(n_rise == 1, "一直按着也不会重新开机");
    run(30000); CHECK(n_rise == 2 && NEAR(rise[1], 27500, 27560), "松开后再按 1.5 秒重新开机 (t=%lu)", n_rise > 1 ? rise[1] : 0);

    printf("S6 相机自己要关机 (写 0x1A=0xA5)\n");
    reset_all(); press_full(1000, 2700); cam_self_off_t = 12000;
    run(14000); CHECK(n_fall == 1 && NEAR(fall[0], 12495, 12510), "0.5 秒后断电 (t=%lu)", n_fall ? fall[0] : 0);

    printf("S7 电池 3.35V: 按了也不开机\n");
    reset_all(); vbat_true = 3350; press_full(1000, 3000); run(6000);
    CHECK(n_rise == 0, "不开 (rise=%d)", n_rise);

    printf("S8 开着时电池掉到 3.25V → 3 秒后标电池低, 10 秒后自动请求关机\n");
    reset_all(); press_full(1000, 2700); vbat_step_t = 10000; vbat_step_v = 3250; cam_ack_delay = 1000;
    run(12000); CHECK(!(reg[0x19] & 2), "刚掉下来不报");
    run(14200); CHECK(reg[0x19] & 2, "连续 3 秒后标电池低 (0x19=0x%02X)", reg[0x19]);
    run(25000); CHECK(n_fall == 1 && NEAR(fall[0], 20000, 22600), "自动请求关机 + 相机回应后断电 (t=%lu)", n_fall ? fall[0] : 0);

    printf("S9 电池掉到 2.9V → 3 秒内直接断电\n");
    reset_all(); press_full(1000, 2700); vbat_step_t = 10000; vbat_step_v = 2900;
    run(16000); CHECK(n_fall == 1 && NEAR(fall[0], 12000, 14100), "直接断电 (t=%lu)", n_fall ? fall[0] : 0);

    printf("S10 出厂基准值: 读到 1210 就用 1210, 读到乱码用 1190\n");
    reset_all(); bgv_save[0] = 1210 >> 8; bgv_save[1] = 1210 & 0xFF; bgv_true = 1210; press_full(1000, 2700);
    run(9000); v = (reg[0x1B] << 8) | reg[0x1C];
    CHECK(reg[0x1F] == 1 && ((reg[0x1D] << 8) | reg[0x1E]) == 1210, "0x1D/0x1E=1210, 来源=出厂");
    CHECK(NEAR(v, 3785, 3815), "电压 %u mV (真值 3800)", v);
    reset_all(); bgv_save[0] = 0xFF; bgv_save[1] = 0xFF; press_full(1000, 2700);
    run(9000); CHECK(reg[0x1F] == 0 && ((reg[0x1D] << 8) | reg[0x1E]) == 1190, "乱码时用默认 1190");

    printf("S11 相机不轮询 (旧固件): 一直开着, 90 秒内灯 B 慢闪\n");
    reset_all(); cam_present = 0; ledb_toggles_win[0] = 10000; ledb_toggles_win[1] = 20000;
    press_full(1000, 2700);
    run(60000); CHECK(state == ST_BOOT && P3_5 == 1, "60 秒还在开机状态, 12V 开着");
    CHECK(ledb_toggles >= 18 && ledb_toggles <= 22, "灯 B 1Hz 慢闪 (10 秒翻转 %d 次)", ledb_toggles);
    run(95000); CHECK(state == ST_ON && P3_5 == 1, "90 秒后算作 ON, 仍开着");

    printf("S12 进 ISP: 只写 0x5A 不动; 0x15 后 3 秒再 0x5A 不动; 0x15 后马上 0x5A → IAP_CONTR=0x60\n");
    reset_all(); press_full(1000, 2700);
    run(5000); reg[0x1A] = 0x5A; run(5100); CHECK(IAP_CONTR == 0, "单写 0x5A 不进 ISP");
    reg[0x1A] = 0x15; run(8200); reg[0x1A] = 0x5A; run(8300); CHECK(IAP_CONTR == 0, "预备超过 2 秒失效");
    reg[0x1A] = 0x15; run(8400); reg[0x1A] = 0x5A; run(8500);
    CHECK(IAP_CONTR == 0x60 && I2CCFG == 0, "预备后执行: IAP_CONTR=0x%02X, I2C 已关", IAP_CONTR);

    printf("\n%d 项检查, %d 项失败\n", checks, fails);
    return fails ? 1 : 0;
}
