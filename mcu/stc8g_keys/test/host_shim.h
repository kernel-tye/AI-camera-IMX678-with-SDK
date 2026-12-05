/* 把 SDCC/STC8G 专有的东西换成普通 C, 让 main.c 能在 PC 上用 gcc 编译跑逻辑测试.
 * 寄存器都变成普通变量; 按键/电池/相机由 sim.c 在 HOST_TICK/HOST_SLEEP/HOST_ADC 里驱动. */
#ifndef HOST_SHIM_H
#define HOST_SHIM_H
#define __data
#define __idata
#define __xdata
#define __at(x)
#define __interrupt(x)
#define __bit unsigned char
#define nop
#define __asm if (0) {
#define __endasm }

extern volatile unsigned char P1, P3, P5, P1M1, P1M0, P3M1, P3M0, P5M1, P5M0, P_SW2, AUXR, TMOD, TL0, TH0;
extern volatile unsigned char TR0, ET0, EA, PCON, WKTCL, WKTCH, ADC_CONTR, ADC_RES, ADC_RESL, ADCCFG, ADCTIM;
extern volatile unsigned char P1_0, P1_1, P1_6, P3_2, P3_3, P3_5, P3_6, P3_7, P5_4, P5_5;
extern volatile unsigned char P_SW1, SCON, SBUF, RI, TI, ES, TR1, TL1, TH1;
extern volatile unsigned char IAP_CONTR;
extern volatile unsigned char I2CCFG, I2CMSCR, I2CMSST, I2CSLCR, I2CSLST, I2CSLADR, I2CTXD, I2CRXD;
#define SL_STAIF 0x40
#define SL_RXIF  0x20
#define SL_TXIF  0x10
#define SL_STOIF 0x08
#define SL_ACKI  0x02

void host_tick(void);
void host_sleep(void);
void host_adc(void);
#define HOST_TICK()  host_tick()
#define HOST_SLEEP() host_sleep()
#define HOST_ADC()   host_adc()
#endif
