/* 相机电源/快门小板固件 —— STC8G1K08 (SOP16), I2C 从机, 7 位地址 0x3A
 * 对应原理图 SCH_dv500_shutter_2026-11-29 (电池 + 升压 12V + P 管开关 + 两段快门 + 2 灯).
 *
 * 引脚 (SOP16 脚号):
 *   1  P1.0 Shutter 快门全按  ┐ 两段快门 U6, 按下接地. 外部 4.7k 上拉到 BAT (R15/R14),
 *   2  P1.1 Focus   快门半按  ┘ 所以设高阻输入. 手册: CCP1(P1.0)/CCP0(P1.1) 能唤醒掉电, 这里用唤醒定时器轮询.
 *   5  P5.4 灯 A (状态灯)     ┐ 灯阴极接单片机, 阳极 4.7k 到 3V3 → 开漏, 写 0 亮.
 *   7  P5.5 灯 B (电源灯)     ┘ 3V3 只有相机开着才有, 所以关机时灯不会亮.
 *   6  VCC = 电池 BAT (Vcc/AVcc/ADC_VRef+ 是同一个脚, ADC 基准就是电池电压)
 *   9/10 P3.0/P3.1 烧录串口 (CN2)
 *   11 P3.2 I2C SCL ┐ 接相机 J5.24/J5.23, 开漏, 不开内部上拉 (内部上拉接的是 BAT, 会把 4.2V 灌进相机).
 *   12 P3.3 I2C SDA ┘ 上拉 R7/R8 在 3V3 上. 相机关着时关掉 I2C 外设.
 *   13 P3.4 BAT_Sense: R9/R10 不焊, 悬空 → 准双向(弱上拉)免得浮空. 电池电压改用 ADC 通道 15 内部基准测.
 *   14 P3.5 PWR_EN: 推挽, 高 = Q2 导通 → Q1 导通 → 相机 12V. 上电默认高阻, R12 下拉 → 关.
 *   3  P1.6 CN4 RXD ← GPS TX (NEO-6M, 9600 8N1). UART1 切到 P1.6/P1.7 (P_SW1 S1_S=10, 手册 RxD_3/TxD_3),
 *      开机时高阻输入, 关机时开漏拉低 (GPS 跟着 3V3 断电, 别让引脚浮空或往断电的模块里灌电).
 *   4  P1.7 CN4 TXD: 不接 GPS (单片机 VCC 是 4.2V, 会伤 3.3V 的 GPS RX), 准双向.
 *   15/16 P3.6/P3.7 空: 准双向.
 *
 * 开关机:
 *   关机时单片机在掉电模式, 唤醒定时器约每 50ms 醒一次看快门.
 *   关机状态按住快门(全按) 1.5 秒 → 开机 (电池低于 VBAT_NOBOOT 不开).
 *   开机状态按住快门 3 秒 → 请求关机: 寄存器 0x19 bit0 置 1, 相机轮询到后保存/卸载 SD,
 *     再往 0x1A 写 0xA5, 单片机 0.5 秒后断电. 相机 SHUTDOWN_TIMEOUT 内没回应也断电.
 *     (注意: 按下那一刻相机已经按"全按"拍了一张, 这是现在相机端的逻辑.)
 *   任何时候按住快门 10 秒 → 立即断电 (相机死机时用).
 *   相机自己想关机 (比如网页关机按钮): 直接往 0x1A 写 0xA5, 单片机 0.5 秒后断电.
 *   电池低于 VBAT_LOW 连续 10 秒 → 自动请求关机; 低于 VBAT_CUT 连续 3 秒 → 立即断电.
 *
 * 寄存器表 (相机读写, 地址自动加一, 读没有副作用). 0x00..0x18 和旧版兼容:
 *   0x00 ID = 0xC8          0x01 固件版本 = 0x02
 *   0x02 按键实时状态 (bit0 半按 bit1 全按, 1=按着, 已消抖 20ms; bit2/bit3 这块板没有, 恒 0)
 *   0x03 半按次数  0x04 全按次数  (各 8 位, 溢出回 0; 0x05/0x06 恒 0)
 *   0x10..0x13 四个逻辑灯的模式: 0 灭 1 亮 2 慢闪(1Hz) 3 快闪(4Hz)    顺序 SD/录像/拍照/电源
 *   0x14..0x17 四个逻辑灯的单次闪: 写 N, 亮 N*10ms
 *     板上只有两个灯: 灯 A = 录像 或 拍照;  灯 B = 电源, SD 活动时反相闪一下.
 *     开机过程中灯 B 慢闪, 等待关机时灯 B 快闪, 电池低时灯 B 每 2 秒闪一下 (单片机自己控制, 盖过相机设置).
 *   0x18 心跳计数 (每 100ms 加一)
 *   0x19 状态: bit0 请求关机  bit1 电池低  bit2 是因为电池低才请求关机
 *   0x1A 电源命令 (可写): 写 0xA5 = 相机已准备好, 可以断电
 *        (固件 4 起) 先写 0x15 (预备), 2 秒内再写 0x5A → 软复位进 STC 自带 ISP, 等 stcgal 在 CN2 上接手.
 *        复位后 PWR_EN 变高阻 → 相机断电 (台架版不受影响), 所以相机要先收尾. 没人接手 ISP 就回到本程序.
 *   0x1B/0x1C 电池电压 mV (高字节在前)       0x1D/0x1E 内部基准电压 mV (出厂值, 读不到用 1190)
 *   0x1F 0x1D 的来源: 1 = 出厂校准值, 0 = 默认 1190
 *   (固件 3 起) GPS 串口转发. 收到的字节进 256 字节环形缓冲, 满了丢最旧的:
 *   0x20 缓冲里有几个字节 (0..255)   0x21 溢出次数 (8 位回绕)
 *   0x22 数据窗口: 每读一个字节取走一个, 地址不自增 (有副作用! 相机先读 0x20, 再从 0x22 读不超过那么多)
 *   0x23..0x3F 读出 0xFF. 地址按 6 位回绕.
 * 时钟: stcgal 烧录时 -t 24000 把内部 IRC 调到 24MHz.
 */
#ifdef HOST_TEST
#include "test/host_shim.h"   /* PC 上跑逻辑测试用, 见 test/ */
#else
#include "stc8g.h"
#define HOST_TICK()
#define HOST_SLEEP()
#define HOST_ADC()
#endif

#define I2C_ADDR   0x3A
#define FW_ID      0xC8
#define FW_VER     0x04
#define NREG       0x20          /* 普通寄存器 0x00..0x1F; 0x20..0x3F 见上 */
#define AMASK      0x3F
#define NKEY       4             /* 0=半按(P1.1) 1=全按(P1.0) 2=键A(P3.6,录像/下移) 3=键B(P3.7,菜单) */
#define DEBOUNCE_MS 20

/* 时间 (毫秒) */
#define PWRON_HOLD_MS    1500
#define SHUTDOWN_HOLD_MS 3000
#define HARDOFF_HOLD_MS  10000
#define I2C_ON_DELAY_MS  200          /* 开 12V 后等 3V3 稳了再开 I2C */
#define BOOT_LED_MAX_MS  90000UL      /* 相机这么久还没来读寄存器, 就不再慢闪 */
#define SHUTDOWN_TIMEOUT 15000UL
#define CUT_DELAY_MS     500

/* 电池电压 (mV), 单节锂电 */
#define VBAT_NOBOOT 3400
#define VBAT_LOW    3300
#define VBAT_CUT    3000
#define BGV_DEFAULT 1190

#define PWR_EN P3_5
#define KEY_FULL (!P1_0)
#define KEY_HALF (!P1_1)
#define KEY_NEXT (!P3_6)         /* 脚15 P3.6 对地按键(内部准双向弱上拉): 平时录像 / 菜单下移 */
#define KEY_MENU (!P3_7)         /* 脚16 P3.7 对地按键(内部准双向弱上拉): 进出屏幕菜单 */
#define LED_A P5_4              /* 0 = 亮 */
#define LED_B P5_5

enum { ST_OFF, ST_BOOT, ST_ON, ST_SHUTDOWN, ST_CUT };

static volatile __data unsigned char reg[NREG];
static volatile unsigned char ra;
static __bit is_dev, is_reg;
static volatile __bit cam_seen;            /* I2C 上有过一次完整的事务 (相机在跑) */

/* GPS 环形缓冲: 串口中断写 head, I2C 中断读 tail. 两个中断同一优先级, 不会互相打断. */
static __xdata unsigned char gps_buf[256];
static volatile unsigned char gps_head, gps_tail, gps_ovf;

/* I2C 读寄存器 a 的值 (只在 I2C 中断里用; 写成宏免得 SDCC 的不可重入函数被中断调用) */
#define REG_RD(a, out) do {                                              \
        if ((a) < NREG) { (out) = reg[(a)]; }                           \
        else if ((a) == 0x20) { (out) = (unsigned char)(gps_head - gps_tail); } \
        else if ((a) == 0x21) { (out) = gps_ovf; }                       \
        else if ((a) == 0x22) {                                          \
            if (gps_head != gps_tail) { (out) = gps_buf[gps_tail]; gps_tail++; } \
            else { (out) = 0; }                                          \
        } else { (out) = 0xFF; }                                         \
    } while (0)

static unsigned char key_cnt[NKEY];
static unsigned char key_stable;
static unsigned char led_pulse[4];
static unsigned int  ms;                   /* 闪灯用的毫秒计数, 回绕无所谓 */
static unsigned char state;
static unsigned long st_ms;                /* 进入当前状态后的毫秒数 */
static unsigned int  full_hold_ms;         /* 全按已按住多久 */
static unsigned int  bgv;
static unsigned int  vbat;
static unsigned char low_s, cut_s;         /* 电池低 连续秒数 */
static unsigned int isp_arm_ms;            /* 0x1A 写了 0x15 后的剩余有效时间 */

/* 出厂基准值: 手册 "idata 0EFH~0F0H, mV, 高字节在前" (ISP 引导程序写进 RAM).
 * SDCC 启动代码会清零整个内部 RAM, 所以在清零之前把它抄到 xdata 的最后两个字节. */
__xdata __at(0x03FE) volatile unsigned char bgv_save[2];
#if defined(__SDCC_VERSION_MAJOR) && (__SDCC_VERSION_MAJOR > 4 || (__SDCC_VERSION_MAJOR == 4 && __SDCC_VERSION_MINOR >= 2))
unsigned char __sdcc_external_startup(void)
#else
unsigned char _sdcc_external_startup(void)   /* SDCC 4.0 的名字; 4.2 起改叫 __sdcc_external_startup */
#endif
{
    bgv_save[0] = *(volatile __idata unsigned char *)0xEF;
    bgv_save[1] = *(volatile __idata unsigned char *)0xF0;
    return 0;                              /* 0 = 继续正常的变量初始化 */
}

/* ---------- I2C 从机中断 (同旧版, 另记录 cam_seen, 允许写 0x1A) ---------- */
void i2c_isr(void) __interrupt(24)
{
    unsigned char st = I2CSLST, v;
    if (st & SL_STAIF) {
        I2CSLST &= ~SL_STAIF;
        is_dev = 1;
    } else if (st & SL_RXIF) {
        unsigned char rx = I2CRXD;
        if (is_dev) {
            is_dev = 0;
            if (rx & 1) {
                /* SLA+R: 此时才装填首字节, 避免写 0x22 地址时提前消费 GPS 缓冲; 先写 I2CTXD 再清标志放开时钟延展 */
                REG_RD(ra, v);
                I2CTXD = v;
            } else {
                /* SLA+W: 主动复位 is_reg, 即使前一次事务丢了 STOP 也能自愈 */
                is_reg = 1;
            }
        } else if (is_reg) {
            is_reg = 0;
            ra = rx & AMASK;
        } else {
            unsigned char a = ra;
            if ((a >= 0x10 && a <= 0x17) || a == 0x1A) { reg[a] = rx; }
            ra = (a + 1) & AMASK;
        }
        I2CSLST &= ~SL_RXIF;
    } else if (st & SL_TXIF) {
        if (st & SL_ACKI) {
            I2CTXD = 0xFF;
        } else {
            if (ra != 0x22) { ra = (ra + 1) & AMASK; }     /* 数据窗口不自增 */
            REG_RD(ra, v);
            I2CTXD = v;
        }
        I2CSLST &= ~SL_TXIF;
    } else if (st & SL_STOIF) {
        I2CSLST &= ~SL_STOIF;
        is_dev = 1;
        is_reg = 1;
        cam_seen = 1;
    }
}

/* 串口 1 中断 (中断号 4): 收 GPS. 满了丢最旧的一个字节 */
void uart_isr(void) __interrupt(4)
{
    if (RI) {
        unsigned char c = SBUF, nh;
        RI = 0;
        nh = gps_head + 1;
        if (nh == gps_tail) { gps_tail++; gps_ovf++; }
        gps_buf[gps_head] = c;
        gps_head = nh;
    }
    if (TI) { TI = 0; }
}

/* GPS 串口: 9600 8N1, 定时器 1 做波特率 (1T, 16 位自动重装: 24MHz / 4 / 9600 = 625 → 0xFD8F) */
static void gps_on(void)
{
    P1M0 &= ~0x40; P1M1 |= 0x40;           /* P1.6 高阻输入 */
    P1_6 = 1;
    P_SW1 = (P_SW1 & 0x3F) | 0x80;         /* S1_S = 10: RxD P1.6, TxD P1.7 */
    TR1 = 0;
    AUXR = (AUXR & ~0x01) | 0x40;          /* S1ST2 = 0 用定时器 1; T1x12 = 1 (1T) */
    TMOD &= 0x0F;                          /* T1 模式 0 = 16 位自动重装 */
    TL1 = 0x8F; TH1 = 0xFD;
    TR1 = 1;
    EA = 0;
    gps_head = 0; gps_tail = 0; gps_ovf = 0;
    EA = 1;
    SCON = 0x50;                           /* 模式 1, 允许接收 */
    RI = 0; TI = 0;
    ES = 1;
}

static void gps_off(void)
{
    ES = 0;
    SCON = 0x00;
    TR1 = 0;
    P1_6 = 0;
    P1M1 |= 0x40; P1M0 |= 0x40;            /* 开漏输出 0 */
}

static volatile __bit tick;
void t0_isr(void) __interrupt(1)
{
    tick = 1;
}

static void wait_tick(void)
{
    HOST_TICK();
    while (!tick) { }
    tick = 0;
}

static void i2c_on(void)
{
    is_dev = 1; is_reg = 1; ra = 0;
    I2CCFG = 0x81;                         /* 使能 I2C, 从机模式 */
    I2CSLADR = (I2C_ADDR << 1);
    I2CSLST = 0x00;
    I2CSLCR = 0x78;
}

static void i2c_off(void)
{
    I2CSLCR = 0x00;
    I2CCFG = 0x00;                         /* 关掉后 P3.2/P3.3 回到开漏口, 锁存为 1 = 松开 */
    P3_2 = 1; P3_3 = 1;
}

/* ---------- ADC: 通道 15 内部基准, VCC = BGV * 1023 / 读数 (手册 16.6.4 的算法, 10 位) ---------- */
static void adc_on(void)
{
    ADCTIM = 0x3F;                         /* 手册示例的时序值, 采样时间放长 */
    ADCCFG = 0x2F;                         /* 右对齐, ADC 时钟 = SYSclk/2/16 */
    ADC_CONTR = 0x8F;                      /* 开电源, 选通道 15 */
}

static void adc_off(void)
{
    ADC_CONTR = 0x00;
}

static unsigned int adc_read(void)
{
    ADC_CONTR |= 0x40;
    HOST_ADC();
    __asm nop __endasm;
    __asm nop __endasm;
    while (!(ADC_CONTR & 0x20)) { }
    ADC_CONTR &= ~0x20;
    return ((unsigned int)(ADC_RES & 0x03) << 8) | ADC_RESL;
}

static unsigned int measure_vbat(void)     /* ADC 要已经 adc_on() 且等过 1ms */
{
    unsigned char i;
    unsigned int sum = 0;
    adc_read(); adc_read();                /* 手册: 丢掉前两次 */
    for (i = 0; i < 8; i++) { sum += adc_read(); }
    sum >>= 3;
    if (sum == 0) { return 0xFFFF; }
    return (unsigned int)((unsigned long)bgv * 1023UL / sum);
}

/* 关机状态下的一次性测量: 开 ADC → 等 2ms → 测 → 关 */
static unsigned int measure_vbat_once(void)
{
    unsigned int v;
    adc_on();
    wait_tick(); wait_tick();
    v = measure_vbat();
    adc_off();
    return v;
}

static void power_off(void)
{
    gps_off();
    i2c_off();
    PWR_EN = 0;
    LED_A = 1; LED_B = 1;
    adc_off();
    reg[0x19] = 0;
    reg[0x1A] = 0;
    state = ST_OFF;
    st_ms = 0;
}

static void power_on(void)
{
    unsigned char i;
    for (i = 0x10; i <= 0x17; i++) { reg[i] = 0; }
    reg[0x13] = 1;                         /* 电源灯默认亮 */
    reg[0x19] = 0;
    reg[0x1A] = 0;
    cam_seen = 0;
    low_s = 0; cut_s = 0;
#ifndef BENCH
    PWR_EN = 1;
#endif
    gps_on();                              /* GPS 跟 3V3 一起上电, 冷启动输出前的乱码会被相机的校验和挡掉 */
    adc_on();                              /* 开机期间 ADC 一直开着, 每秒测一次 */
    state = ST_BOOT;
    st_ms = 0;
}

/* 掉电约 50ms (唤醒定时器 100 次 * 0.5ms, 32kHz 误差大, 大概就行) */
static void sleep_50ms(void)
{
    TR0 = 0;
    WKTCL = 99;
    WKTCH = 0x80;                          /* WKTEN */
    PCON |= 0x02;                          /* PD: 进掉电 */
    HOST_SLEEP();
    __asm nop __endasm;
    __asm nop __endasm;
    __asm nop __endasm;
    __asm nop __endasm;
    WKTCH = 0x00;
    TL0 = 0x40; TH0 = 0xA2;
    tick = 0;
    TR0 = 1;
}

static unsigned char read_keys(void)      /* 1=按着 */
{
    unsigned char k = 0;
    if (KEY_HALF) { k |= 0x01; }
    if (KEY_FULL) { k |= 0x02; }
    if (KEY_NEXT) { k |= 0x04; }
    if (KEY_MENU) { k |= 0x08; }
    return k;
}

static __bit led_mode_on(unsigned char m)
{
    if (m == 1) { return 1; }
    if (m == 2) { return (ms % 1000) < 500; }
    if (m == 3) { return (ms % 250) < 125; }
    return 0;
}

static void update_leds(void)
{
    __bit a, b;
    unsigned char i, on = 0;               /* bit i = 逻辑灯 i 亮 (SDCC 不支持 __bit 数组) */
    for (i = 0; i < 4; i++) {
        if (led_pulse[i] || led_mode_on(reg[0x10 + i])) { on |= (1 << i); }
    }
    a = (on & 0x06) != 0;                  /* 录像 或 拍照 */
    b = ((on >> 3) ^ on) & 1;              /* 电源, SD 活动反相闪 */
    if (state == ST_BOOT && !cam_seen && st_ms < BOOT_LED_MAX_MS) { b = (ms % 1000) < 500; }
    else if (state == ST_SHUTDOWN || state == ST_CUT) { b = (ms % 250) < 125; }
    else if (reg[0x19] & 0x02) { b = (ms % 2000) < 100; }
    LED_A = !a;
    LED_B = !b;
}

void main(void)
{
    unsigned char i, raw, last_raw = 0, same_ms = 0, sub10 = 0, hb100 = 0;
    unsigned int sec_ms = 0;
    __bit need_release = 0;

    /* 先写锁存再改口模式 (上电默认高阻, 这样不会有毛刺): */
    P1 = 0xBF;                             /* P1.6 = 0 (GPS RXD 关机拉低), 其余 1 */
    P3 = 0xDF;                             /* P3.5 = 0 (PWR_EN 关), 其余 1 */
    P5 = 0xFF;                             /* 灯灭 */
    P1M1 = 0x43; P1M0 = 0x40;              /* P1.0/P1.1 高阻输入, P1.6 开漏输出 0, 其余准双向 */
    P3M1 = 0x0C; P3M0 = 0x2C;              /* P3.2/P3.3 开漏, P3.5 推挽, P3.6/P3.7 准双向(内上拉) */
    P3_6 = 1; P3_7 = 1;
    P5M1 = 0x30; P5M0 = 0x30;              /* P5.4/P5.5 开漏 */

    P_SW2 = 0x80 | 0x30;                   /* EAXFR=1; I2C_S=11 -> SCL P3.2 SDA P3.3 */

    bgv = ((unsigned int)bgv_save[0] << 8) | bgv_save[1];
    for (i = 0; i < NREG; i++) { reg[i] = 0; }
    if (bgv >= 1100 && bgv <= 1300) { reg[0x1F] = 1; }
    else { bgv = BGV_DEFAULT; reg[0x1F] = 0; }
    reg[0x00] = FW_ID;
#ifdef BENCH
    reg[0x01] = FW_VER | 0x80;             /* 台架版: 版本号最高位置 1 */
#else
    reg[0x01] = FW_VER;
#endif
    reg[0x1D] = bgv >> 8;
    reg[0x1E] = bgv & 0xFF;

    AUXR |= 0x80;                          /* T0 1T */
    TMOD &= 0xF0;                          /* T0 16 位自动重装, 1ms @24MHz */
    TL0 = 0x40; TH0 = 0xA2;
    TR0 = 1; ET0 = 1;
    EA = 1;

    power_off();
    key_stable = read_keys();
    if (key_stable) { need_release = 1; }  /* 上电时正按着, 先等松开 */

    for (;;) {
        /* ---------- 关机: 掉电睡觉, 醒来看快门 ---------- */
#ifdef BENCH
        /* 台架模式(make bench): 相机由外部电源供电, 升压不用. 不动 PWR_EN, 一直当"开着", I2C 常开.
         * 长按/低电/相机写 0xA5 导致的 power_off 也立刻回到开着. */
        if (state == ST_OFF) { power_on(); continue; }
#endif
        if (state == ST_OFF) {
            if (!KEY_FULL) {
                need_release = 0;
                full_hold_ms = 0;
                sleep_50ms();
                continue;
            }
            wait_tick();
            if (need_release) { continue; }
            if (++full_hold_ms >= PWRON_HOLD_MS) {
                full_hold_ms = 0;
                vbat = measure_vbat_once();
                need_release = 1;          /* 开机后这一下不算拍照, 也不再算开机 */
                if (vbat >= VBAT_NOBOOT) {
                    power_on();
                    key_stable = read_keys();
                    last_raw = key_stable;
                }
            }
            continue;
        }

        /* ---------- 开着: 1ms 一拍 ---------- */
        wait_tick();
        ms++;
        st_ms++;

        if (state == ST_BOOT && st_ms == I2C_ON_DELAY_MS) { i2c_on(); }
        if (state == ST_BOOT && st_ms > I2C_ON_DELAY_MS && (cam_seen || st_ms >= BOOT_LED_MAX_MS)) {
            state = ST_ON;                 /* 相机没来读也照样算开着, 只是灯不再慢闪 */
        }

        /* 按键消抖 */
        raw = read_keys();
        if (raw != last_raw) { last_raw = raw; same_ms = 0; }
        else if (same_ms < DEBOUNCE_MS) {
            same_ms++;
            if (same_ms == DEBOUNCE_MS && raw != key_stable) {
                unsigned char down = raw & ~key_stable;
                if (!need_release) {
                    for (i = 0; i < NKEY; i++) {
                        if (down & (1 << i)) { key_cnt[i]++; }
                    }
                }
                key_stable = raw;
                if (!(raw & 0x02)) { need_release = 0; }
            }
        }

        /* 长按快门 */
        if (key_stable & 0x02) {
            if (full_hold_ms < 0xFFFF) { full_hold_ms++; }
            if (full_hold_ms == HARDOFF_HOLD_MS) {
                power_off();
                need_release = 1;
                continue;
            }
            if (full_hold_ms == SHUTDOWN_HOLD_MS && !need_release && state == ST_ON) {
                reg[0x19] = (reg[0x19] & ~0x04) | 0x01;
                state = ST_SHUTDOWN;
                st_ms = 0;
            }
        } else {
            full_hold_ms = 0;
        }

        /* 相机说可以断电 (可能是回应我们的关机请求, 也可能是它自己要关) */
        /* 相机要求进 ISP 烧录: 先 0x15 预备, 2 秒内 0x5A 执行. 软复位后 STC 引导程序在 P3.0/P3.1 等 stcgal 的 0x7F,
         * 等不到就回到本程序 (手册 6.3.2: IAP_CONTR 的 SWBS=1 + SWRST=1 → 从 ISP 区启动). */
        if (reg[0x1A] == 0x15) { reg[0x1A] = 0; isp_arm_ms = 2000; }
        else if (reg[0x1A] == 0x5A) {
            reg[0x1A] = 0;
            if (isp_arm_ms) {
                i2c_off();
                LED_A = 1; LED_B = 1;
                IAP_CONTR = 0x60;
                for (;;) { wait_tick(); }          /* 真机走不到这里; PC 测试里停在这 */
            }
        }
        if (isp_arm_ms) { isp_arm_ms--; }

        if (reg[0x1A] == 0xA5 && state != ST_CUT) {
            state = ST_CUT;
            st_ms = 0;
        }
        if (state == ST_SHUTDOWN && st_ms >= SHUTDOWN_TIMEOUT) { state = ST_CUT; st_ms = CUT_DELAY_MS; }
        if (state == ST_CUT && st_ms >= CUT_DELAY_MS) {
            power_off();
            need_release = (key_stable & 0x02) ? 1 : 0;
            continue;
        }

        /* 每秒测一次电池 */
        if (++sec_ms >= 1000) {
            sec_ms = 0;
            vbat = measure_vbat();
            if (vbat < VBAT_LOW) { if (low_s < 255) { low_s++; } } else { low_s = 0; }
            if (vbat < VBAT_CUT) { if (cut_s < 255) { cut_s++; } } else { cut_s = 0; }
            EA = 0;
            reg[0x1B] = vbat >> 8;
            reg[0x1C] = vbat & 0xFF;
            if (low_s >= 3) { reg[0x19] |= 0x02; }
            EA = 1;
            if (cut_s >= 3) {
                power_off();
                continue;
            }
            if (low_s >= 10 && state == ST_ON) {
                reg[0x19] |= 0x05;
                state = ST_SHUTDOWN;
                st_ms = 0;
            }
        }

        /* 每 10ms: 寄存器 + 灯 */
        if (++sub10 < 10) { continue; }
        sub10 = 0;
        EA = 0;
        reg[0x02] = key_stable;
        reg[0x03] = key_cnt[0];
        reg[0x04] = key_cnt[1];
        reg[0x05] = key_cnt[2];
        reg[0x06] = key_cnt[3];
        for (i = 0; i < 4; i++) {
            if (reg[0x14 + i]) { led_pulse[i] = reg[0x14 + i]; reg[0x14 + i] = 0; }
        }
        if (++hb100 >= 10) { hb100 = 0; reg[0x18]++; }
        EA = 1;
        for (i = 0; i < 4; i++) { if (led_pulse[i]) { led_pulse[i]--; } }
        update_leds();
    }
}
