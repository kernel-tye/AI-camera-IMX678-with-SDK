/* STC8G1K08 用到的寄存器(只列本固件用的). 地址出自 STC8G 英文手册 (STC8G-en.pdf):
 * P_SW2=BAH, PxM1/PxM0: P1=91/92H P3=B1/B2H P5=C9/CAH, AUXR=8EH, I2C 扩展寄存器 FE80H..FE87H(要先置 EAXFR).
 * I2C 中断号 24 (手册示例 "interrupt 24").
 * 2026-11-29 加: ADC (16.1 节: ADC_CONTR BCH, ADC_RES BDH, ADC_RESL BEH, ADCCFG DEH, ADCTIM FEA8H),
 *               掉电唤醒定时器 (6.6 节: WKTCL AAH, WKTCH ABH, bit7=WKTEN), PCON 87H (bit1 PD). */
#ifndef STC8G_H
#define STC8G_H
#include <8051.h>              /* SDCC 自带: P1 P3 TMOD TL0 TH0 TR0 ET0 EA PCON 等标准 8051 寄存器 */

__sfr __at(0x8E) AUXR;
__sfr __at(0xC7) IAP_CONTR;   /* b7 IAPEN b6 SWBS b5 SWRST: 写 0x60 = 软复位进 ISP (手册 6.3.2) */
__sfr __at(0xBA) P_SW2;
__sfr __at(0xA2) P_SW1;       /* b7..6 S1_S 串口 1 引脚: 00 P3.0/P3.1, 01 P3.6/P3.7, 10 P1.6/P1.7 (2026-11-30 加, GPS) */
__sfr __at(0x91) P1M1;
__sfr __at(0x92) P1M0;
__sfr __at(0xB1) P3M1;
__sfr __at(0xB2) P3M0;
__sfr __at(0xC8) P5;
__sfr __at(0xC9) P5M1;
__sfr __at(0xCA) P5M0;
__sbit __at(0xCC) P5_4;
__sbit __at(0xCD) P5_5;

__sfr __at(0xBC) ADC_CONTR;    /* b7 ADC_POWER b6 ADC_START b5 ADC_FLAG b3..0 通道 (15 = 内部 1.19V) */
__sfr __at(0xBD) ADC_RES;
__sfr __at(0xBE) ADC_RESL;
__sfr __at(0xDE) ADCCFG;       /* b5 RESFMT(1=右对齐) b3..0 SPEED */
__sfr __at(0xAA) WKTCL;
__sfr __at(0xAB) WKTCH;        /* b7 WKTEN; 计数一次约 0.5ms (32kHz/16), 写入值 = 次数 - 1 */

#define XREG(a) (*(volatile __xdata unsigned char *)(a))
#define I2CCFG   XREG(0xFE80)
#define I2CMSCR  XREG(0xFE81)
#define I2CMSST  XREG(0xFE82)
#define I2CSLCR  XREG(0xFE83)
#define I2CSLST  XREG(0xFE84)
#define I2CSLADR XREG(0xFE85)
#define I2CTXD   XREG(0xFE86)
#define I2CRXD   XREG(0xFE87)
#define ADCTIM   XREG(0xFEA8)

/* I2CSLST 位 */
#define SL_STAIF 0x40
#define SL_RXIF  0x20
#define SL_TXIF  0x10
#define SL_STOIF 0x08
#define SL_ACKI  0x02
#endif
