/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal (FRASIL 3.4.1 base/bsp/chip/fm1_clock.h, github.com/styvesgoupil/frasil: the
 * registers, the stock values and the PLL1 steps); cut down for fm1-dock (only PLL1's multiplier: 360 or 396 MHz) */
/* The FM-1's system clock. M-VAVE's boot loader leaves PLL1 = 24 MHz / 12 * 270 = 540 MHz (0x119A8 0x0940022B,
 * 0x119AC 0x0750310C), the system clock 2/3 of it (0x10014 [7:0] = 6): 360 MHz; HSB /2 = 180, LSB /3 = 60 (0x10008
 * 0x00010200). fm1_clock_pll1 sets another multiplier by m-bootloader's own steps (github.com/jvitkauskas/m-bootloader,
 * MIT, src/platform.c hal_clock_a): the system clock onto the crystal (0x1000C bit 8 clear) while PLL1 restarts, then
 * back onto the mux. 297: 396 MHz, JieLi's top, which its SDK marks not for mass production; HSB and LSB follow (198 /
 * 66 MHz: the LCD's SPI and the flash's serial clock 10 % faster); the audio PLL (PLL0), TIMER4 (the crystal) and the
 * UARTs (48 MHz) are not touched. From RAM with the interrupts off (the flash's clock moves under it), the waits on
 * TIMER4, inline. A soft reset keeps PLL1: fm1-dock puts the stock clock back before each of its resets and at its
 * start (fm1_clock_restore), so no boot loader, update loader or other firmware starts above stock. */
#pragma once
#include <stdint.h>
#include "fm1_flash.h"                                  /* RAMFN, RAMINL, FL_FAR, REG32 */

#define CLK_HSB_CON   REG32(0x10008u)                   /* [17:16] HSB divider - 1, [10:8] LSB divider - 1 */
#define CLK_MUX_CON   REG32(0x1000Cu)                   /* bit 8: the system clock from the PLL mux */
#define CLK_SYS_CON   REG32(0x10014u)                   /* [7:0] the system clock's source: 6 = PLL1 * 2/3 */
#define CLK_PLL1_CON0 REG32(0x119A8u)                   /* [1:0] enable, run; [6:2] reference divider - 2 */
#define CLK_PLL1_CON1 REG32(0x119ACu)                   /* [11:0] multiplier - 2 */
#define CLK_T4_CNT    REG32(0x10804u)                   /* TIMER4, 24 MHz from the crystal (fm1_time.h) */
#define CLK_STOCK_SYS   6u
#define CLK_STOCK_PLL0  0x0940022Bu
#define CLK_STOCK_PLL1  0x0750310Cu
#define CLK_STOCK_HSB   0x00010200u
#define CLK_MUL_360     270u
#define CLK_MUL_396     297u

RAMINL void fm1_clock_wait_us(uint32_t us)              /* (inline: RAM code calls nothing) */
{
    uint32_t t0 = CLK_T4_CNT;
    while ((uint32_t)(CLK_T4_CNT - t0) < us * 24u)
        ;
}

static RAMFN void fm1_clock_pll1_ram(uint32_t mul)
{
    CLK_MUX_CON &= ~(1u << 8);                          /* the system clock on the crystal meanwhile */
    __asm__ volatile("csync" ::: "memory");
    fm1_clock_wait_us(20);
    CLK_PLL1_CON0 = CLK_STOCK_PLL0 & ~3u;               /* PLL1 stopped */
    CLK_PLL1_CON1 = (CLK_STOCK_PLL1 & ~0xFFFu) | (mul - 2u);
    CLK_PLL1_CON0 |= 1u;                                /* on */
    fm1_clock_wait_us(100);
    CLK_PLL1_CON0 |= 2u;                                /* running */
    fm1_clock_wait_us(900);                             /* (its lock, as m-bootloader waits) */
    CLK_SYS_CON = (CLK_SYS_CON & ~0xFFu) | CLK_STOCK_SYS;   /* 2/3 of it */
    CLK_HSB_CON = (CLK_HSB_CON & ~0x30700u) | CLK_STOCK_HSB;  /* HSB /2, LSB /3 (as they were) */
    CLK_MUX_CON |= (1u << 6) | (1u << 7);
    CLK_MUX_CON |= (1u << 8);                           /* back onto the mux */
    __asm__ volatile("csync" ::: "memory");
    fm1_clock_wait_us(20);
}

/* the system clock in kHz when it runs on PLL1 * 2/3 as the stock set-up does (any multiplier), else 0 (unknown:
 * another boot loader's, or fm1-emu, which has no PLL) */
static inline uint32_t fm1_clock_khz(void)
{
    if ((CLK_SYS_CON & 0xFFu) != CLK_STOCK_SYS || !(CLK_MUX_CON & (1u << 8)) ||
        (CLK_PLL1_CON0 & ~0x7Cu) != (CLK_STOCK_PLL0 & ~0x7Cu) || (((CLK_PLL1_CON0 >> 2) & 31u) + 2u) != 12u)
        return 0;
    return 24000u / 12u * ((CLK_PLL1_CON1 & 0xFFFu) + 2u) * 2u / 3u;
}

/* PLL1 to mul (CLK_MUL_360 / CLK_MUL_396), only from the stock set-up (so never under another boot loader's clock);
 * 1 set, 0 not. The caller has the interrupts off and core 1 idle in RAM */
static inline int fm1_clock_pll1(uint32_t mul)
{
    uint32_t k = fm1_clock_khz();
    if (!k || k == 24000u / 12u * mul * 2u / 3u)
        return 0;
    FL_FAR(fm1_clock_pll1_ram)(mul);
    return 1;
}

/* (before a reset, and at the start) PLL1 back to the stock multiplier if it runs with another; nothing otherwise */
static inline void fm1_clock_restore(void)
{
    if (fm1_clock_khz() && (CLK_PLL1_CON1 & 0xFFFu) != (CLK_STOCK_PLL1 & 0xFFFu))
        FL_FAR(fm1_clock_pll1_ram)(CLK_MUL_360);
}
