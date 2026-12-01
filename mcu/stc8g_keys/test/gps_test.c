/* GPS 转发逻辑测试 (PC, gcc): 串口中断喂字节 → 按相机的读法模拟 I2C 读 0x20 / 0x22, 核对取出的数据.
 * 编译运行: make gpstest.  只测缓冲/寄存器逻辑, 串口波特率和 I2C 时序要上板子测. */
#include <stdio.h>
#include <string.h>
#include "host_shim.h"

volatile unsigned char P1, P3, P5, P1M1, P1M0, P3M1, P3M0, P5M1, P5M0, P_SW2, AUXR, TMOD, TL0, TH0;
volatile unsigned char TR0, ET0, EA, PCON, WKTCL, WKTCH, ADC_CONTR, ADC_RES, ADC_RESL, ADCCFG, ADCTIM;
volatile unsigned char P1_0 = 1, P1_1 = 1, P1_6, P3_2, P3_3, P3_5, P3_6 = 1, P3_7 = 1, P5_4, P5_5;
volatile unsigned char P_SW1, SCON, SBUF, RI, TI, ES, TR1, TL1, TH1;
volatile unsigned char I2CCFG, I2CMSCR, I2CMSST, I2CSLCR, I2CSLST, I2CSLADR, I2CTXD, I2CRXD;
void host_tick(void) {}
void host_sleep(void) {}
void host_adc(void) {}

#define main fw_main
#include "../main.c"
#undef main

static void ev(unsigned char st, unsigned char rx) { I2CSLST = st; I2CRXD = rx; i2c_isr(); }

/* 相机的 mcu_read: [S] addr+W reg [Sr] addr+R  读 n 字节, 最后一个 NACK [P] */
static void i2c_read(unsigned char r, unsigned char *out, int n)
{
    int i;
    ev(SL_STAIF, 0); ev(SL_RXIF, 0x3A << 1); ev(SL_RXIF, r);
    ev(SL_STAIF, 0); ev(SL_RXIF, (0x3A << 1) | 1);
    for (i = 0; i < n; i++) {
        out[i] = I2CTXD;
        ev(SL_TXIF | (i == n - 1 ? SL_ACKI : 0), 0);
    }
    ev(SL_STOIF, 0);
}

static void uart_put(const char *s) { for (; *s; s++) { SBUF = (unsigned char)*s; RI = 1; uart_isr(); } }

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
    unsigned char c[2], d[300], r[32];
    char got[2000] = "";
    const char *nmea = "$GPRMC,123519,A,5323.1000,N,00615.4200,W,000.5,054.7,301126,,,A*7C\r\n"
                       "$GPGGA,123519,5323.1000,N,00615.4200,W,1,08,0.9,45.4,M,46.9,M,,*41\r\n";
    int k, total = 0, rounds = 0;

    is_dev = 1; is_reg = 1; ra = 0;
    reg[0] = FW_ID; reg[1] = FW_VER;
    gps_on();

    /* 1. 普通寄存器 0x00..0x1F 照旧, 不会碰到 GPS 缓冲 */
    uart_put("ABC");
    i2c_read(0x00, r, 32);
    CHECK(r[0] == 0xC8 && r[1] == 3, "id/ver %02x %02x", r[0], r[1]);
    i2c_read(0x20, c, 2);
    CHECK(c[0] == 3 && c[1] == 0, "count after ABC = %d ovf %d", c[0], c[1]);
    i2c_read(0x22, d, 3);
    CHECK(!memcmp(d, "ABC", 3), "data ABC got %.3s", d);
    i2c_read(0x20, c, 2);
    CHECK(c[0] == 0, "empty after read: %d", c[0]);

    /* 2. 边收边按相机的方式取 (每轮最多 64), 拼回来应与原文完全一致 */
    {
        const char *p = nmea;
        while (*p || rounds < 200) {
            int burst = 19;                       /* 9600 波特 20ms 约 19 字节 */
            while (burst-- && *p) { char t[2] = {*p++, 0}; uart_put(t); }
            i2c_read(0x20, c, 2);
            k = c[0] > 64 ? 64 : c[0];
            if (k) { i2c_read(0x22, d, k); memcpy(got + total, d, (size_t)k); total += k; }
            rounds++;
            if (!*p && c[0] == 0) { break; }
        }
        got[total] = 0;
        CHECK(!strcmp(got, nmea), "reassembled differs (%d vs %d bytes)", total, (int)strlen(nmea));
    }

    /* 3. 相机不来读: 满了丢最旧, 缓冲里留最新的 255 字节, 溢出计数涨 */
    {
        int i;
        for (i = 0; i < 300; i++) { char t[2] = {(char)('a' + i % 26), 0}; uart_put(t); }
        i2c_read(0x20, c, 2);
        CHECK(c[0] == 255, "full count %d", c[0]);
        CHECK(c[1] == 45, "ovf %d (want 45)", c[1]);
        i2c_read(0x22, d, 64);
        CHECK(d[0] == 'a' + 45 % 26, "oldest kept = %c", d[0]);
    }

    /* 4. 缓冲空时读 0x22 给 0, 不会把 tail 推过 head */
    gps_on();
    i2c_read(0x22, d, 4);
    i2c_read(0x20, c, 2);
    CHECK(c[0] == 0 && d[0] == 0, "empty read: cnt %d d0 %d", c[0], d[0]);

    /* 5. 关机后再开, 缓冲清空, 引脚模式对 */
    gps_off();
    CHECK((P1M1 & 0x40) && (P1M0 & 0x40) && P1_6 == 0 && ES == 0, "gps_off pin/irq");
    gps_on();
    CHECK((P1M1 & 0x40) && !(P1M0 & 0x40) && ES == 1 && SCON == 0x50 && (P_SW1 & 0xC0) == 0x80, "gps_on pin/uart");
    CHECK(TL1 == 0x8F && TH1 == 0xFD && (AUXR & 0x41) == 0x40, "baud regs");

    /* 6. 只写 0x22 地址不发读 (如总线探测/异常中断), 不应提前消费 GPS 缓冲 */
    gps_on();
    uart_put("XY");
    ev(SL_STAIF, 0); ev(SL_RXIF, 0x3A << 1); ev(SL_RXIF, 0x22); ev(SL_STOIF, 0);
    i2c_read(0x20, c, 2);
    CHECK(c[0] == 2, "write-only 0x22 should not pop: cnt=%d", c[0]);
    i2c_read(0x22, d, 2);
    CHECK(!memcmp(d, "XY", 2), "data after write-only 0x22 got %.2s", d);

    /* 7. 上一笔事务丢了 STOP, 下一笔 SLA+W 仍能自动复位 is_reg 自愈 */
    ev(SL_STAIF, 0); ev(SL_RXIF, 0x3A << 1); ev(SL_RXIF, 0x10); /* 故意不发 SL_STOIF */
    ev(SL_STAIF, 0); ev(SL_RXIF, 0x3A << 1); ev(SL_RXIF, 0x11); ev(SL_RXIF, 0x02); ev(SL_STOIF, 0);
    CHECK(reg[0x11] == 0x02, "missed-STOP recovery failed: reg[0x11]=%02x", reg[0x11]);

    printf(fails ? "GPS 测试: %d 项失败\n" : "GPS 测试: 全部通过\n", fails);
    return fails ? 1 : 0;
}
