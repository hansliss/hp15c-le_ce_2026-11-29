#ifndef HP15C_CE_BOARD_H
#define HP15C_CE_BOARD_H

#include <stdbool.h>
#include <stdint.h>

enum { CE_CLOCK_HZ = 115000, CE_UI_CLOCK_HZ = 16384 };
#define CE_LCD_RAM UINT32_C(0x40080014)

void ce_board_init(void);
uint32_t ce_board_ticks(void);
uint32_t ce_board_elapsed(uint32_t since);
void ce_board_contacts(uint32_t raw[2]);
bool ce_board_on_pressed(void);
bool ce_board_lcd_enable(void);
bool ce_board_lcd_disable(void);
void ce_board_blink(bool enabled);
void ce_board_sleep(void);
unsigned ce_board_ui_clock_start(void);
uint32_t ce_board_ui_ticks(void);
void ce_board_ui_clock_stop(void);
typedef struct {
    unsigned mhz;
    uint32_t flash_control;
    bool flash_high_speed;
    bool pll;
    bool pll_internal;
} CeBoardClock;

typedef enum {
    CE_PLL_OK,
    CE_PLL_REFERENCE_FAILED,
    CE_PLL_LOCK_TIMEOUT,
    CE_PLL_FLASH_TIMEOUT,
    CE_PLL_POWER_TIMEOUT,
    CE_PLL_CLOCK_REJECTED,
    CE_PLL_BASE_CLOCK_FAILED,
    CE_PLL_TIMER_UNAVAILABLE,
    CE_PLL_TIMER_USING_RCSYS
} CePllResult;

bool ce_board_benchmark_start(CeBoardClock *clock, unsigned mhz);
CePllResult ce_board_benchmark_pll(CeBoardClock *clock);
void ce_board_benchmark_stop(CeBoardClock *clock);

#endif
