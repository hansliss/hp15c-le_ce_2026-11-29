#include "ce_board.h"
#include <stdbool.h>
#include <stdint.h>

#define REG(address) (*(volatile uint32_t *)(uintptr_t)(address))
#define BIT(n) (UINT32_C(1) << (n))
#define PM 0x400e0000u
#define SCIF 0x400e0800u
#define FLASH_FCR 0x400a0000u
#define GPIO_A 0x400e1000u
#define GPIO_B 0x400e1200u
#define GPIO_C 0x400e1400u
#define BPM 0x400f0000u
#define BSCIF 0x400f0400u
#define AST 0x400f0800u
#define EIC 0x400f1000u
#define LCD 0x40080000u
#define SCR 0xe000ed10u
#define NVIC_ISER 0xe000e100u
#define NVIC_ICER 0xe000e180u
#define NVIC_ISPR 0xe000e200u
#define NVIC_ICPR 0xe000e280u
#define SYSTICK 0xe000e010u

enum {
    GPER_SET = 0x04, GPER_CLEAR = 0x08,
    PMR0_SET = 0x14, PMR0_CLEAR = 0x18,
    PMR1_SET = 0x24, PMR1_CLEAR = 0x28,
    PMR2_SET = 0x34, PMR2_CLEAR = 0x38,
    ODER_SET = 0x44, ODER_CLEAR = 0x48,
    OVR_SET = 0x54, OVR_CLEAR = 0x58, PVR = 0x60,
    PUER_SET = 0x74, PUER_CLEAR = 0x78,
    PDER_SET = 0x84, PDER_CLEAR = 0x88,
    SCHMITT_SET = 0x164
};

enum {
    ROWS = BIT(3) | BIT(4) | BIT(5) | BIT(6),
    COLS_A = BIT(7), COLS_B = 0x3d, COLS_C = 0x87,
    ON_PIN = BIT(1), ON_CONTACT = 30
};

enum {
    LCD_DISABLE = BIT(0), LCD_ENABLE = BIT(1), LCD_CLEAR = BIT(8),
    LCD_STOP_FRAME_COUNTERS = BIT(2) | BIT(4) | BIT(6),
    LCD_STATUS_ENABLED = BIT(4)
};

static void protected_write(unsigned base, unsigned unlock, unsigned offset, uint32_t value)
{
    REG(base + unlock) = 0xaa000000u | offset;
    REG(base + offset) = value;
}

static void gpio_input(unsigned port, unsigned mask)
{
    REG(port + ODER_CLEAR) = mask;
    REG(port + SCHMITT_SET) = mask;
    REG(port + PMR0_CLEAR) = mask;
    REG(port + PMR1_CLEAR) = mask;
    REG(port + PMR2_CLEAR) = mask;
    REG(port + PDER_CLEAR) = mask;
    REG(port + PUER_SET) = mask;
    REG(port + GPER_SET) = mask;
}

static void enable_awake_on_bias(void)
{
    /* Stock drives PA5 high after its LCD call. Set the latch before
     * enabling the pad so the output does not briefly drive low. */
    REG(GPIO_A + OVR_SET) = BIT(5);
    REG(GPIO_A + PDER_CLEAR) = BIT(5);
    REG(GPIO_A + PUER_SET) = BIT(5);
    REG(GPIO_A + GPER_SET) = BIT(5);
    REG(GPIO_A + ODER_SET) = BIT(5);
}

static void keyboard_init(void)
{
    enable_awake_on_bias();
    gpio_input(GPIO_A, COLS_A);
    gpio_input(GPIO_B, COLS_B | ON_PIN);
    gpio_input(GPIO_C, COLS_C);
    REG(GPIO_C + ODER_CLEAR) = ROWS;
    REG(GPIO_C + OVR_CLEAR) = ROWS;
    REG(GPIO_C + PUER_CLEAR) = ROWS;
    REG(GPIO_C + PDER_CLEAR) = ROWS;
    REG(GPIO_C + GPER_SET) = ROWS;
}

bool ce_board_on_pressed(void)
{
    return !(REG(GPIO_B + PVR) & ON_PIN);
}

static const uint32_t lcd_ports[] = {GPIO_A, GPIO_B, GPIO_C};
static const uint32_t lcd_masks[] = {0x001fff00, 0x00000fc0, 0x03ff8000};

static void lcd_configure_pins(void)
{
    /* Peripheral F drives PA8–PA20, PB6–PB11 and PC15–PC25. */
    for (unsigned i = 0; i < 3; ++i) {
        unsigned port = lcd_ports[i], mask = lcd_masks[i];
        REG(port + PUER_CLEAR) = mask;
        REG(port + PDER_CLEAR) = mask;
        REG(port + PMR0_SET) = mask;
        REG(port + PMR1_CLEAR) = mask;
        REG(port + PMR2_SET) = mask;
        REG(port + GPER_CLEAR) = mask;
    }
}

void ce_board_nmi(void)
{
    REG(EIC + 0x10) = 1;
    REG(EIC + 0x04) = 1;
    /* IRQ 0 stays masked by PRIMASK. Its pending bit makes WFI return
     * even if the NMI arrives just before the WFI instruction. */
    REG(NVIC_ISPR) = 1;
    __asm__ volatile("dsb" ::: "memory");
}

void ce_board_sleep(void)
{
    REG(SYSTICK) = 0;
    while (ce_board_on_pressed())
        ;
#ifndef CE_STOCK_HANDOFF
    protected_write(PM, 0x58, 0x34, REG(PM + 0x34) | BIT(4));
#endif
    /* PB1 is GPIO while awake and EIC EXTINT0 in peripheral function C
     * while asleep. EXTINT0 is the Cortex-M NMI input. */
    REG(GPIO_B + PMR0_CLEAR) = ON_PIN;
    REG(GPIO_B + PMR1_SET) = ON_PIN;
    REG(GPIO_B + PMR2_CLEAR) = ON_PIN;
    REG(EIC + 0x14) |= 1;  /* Level. */
    REG(EIC + 0x1c) &= ~1u; /* Low. */
    REG(EIC + 0x20) &= ~1u; /* Unfiltered. */
    REG(EIC + 0x28) |= 1;  /* Asynchronous. */
    REG(EIC + 0x30) = 1;
    REG(EIC + 0x10) = 1;
    uint32_t mode = REG(BPM + 0x1c) & ~0x3300u;
    protected_write(BPM, 0x18, 0x1c, mode | BIT(9));
    REG(SCR) |= BIT(2);
    REG(NVIC_ICPR) = 1;
    REG(NVIC_ISER) = 1;
    REG(GPIO_B + GPER_CLEAR) = ON_PIN;
    REG(EIC) = 1;
    do {
        __asm__ volatile("dsb\n\twfi\n\tisb" ::: "memory");
    } while (!(REG(NVIC_ISPR) & 1));
    REG(EIC + 0x04) = 1;
    REG(EIC + 0x10) = 1;
    REG(NVIC_ICER) = 1;
    REG(NVIC_ICPR) = 1;
    REG(EIC + 0x34) = 1;
    gpio_input(GPIO_B, ON_PIN);
    REG(SCR) &= ~BIT(2);
    protected_write(BPM, 0x18, 0x1c, mode);
    REG(SYSTICK + 8) = 0;
    REG(SYSTICK) = 5;
}
/* SysTick runs freely at RCSYS. Polling the counter keeps it usable with
 * interrupts masked during long calculations and diagnostic screens. */
enum { TICK_MASK = 0xffffff };

uint32_t ce_board_ticks(void)
{
    return REG(SYSTICK + 8);
}

uint32_t ce_board_elapsed(uint32_t since)
{
    return (since - ce_board_ticks()) & TICK_MASK;
}

static void wait_ticks(uint32_t ticks)
{
    uint32_t since = ce_board_ticks();
    while (ce_board_elapsed(since) < ticks)
        ;
}

void ce_board_init(void)
{
    protected_write(PM, 0x58, 0x00, 0);
    protected_write(PM, 0x58, 0x04, 0);
    protected_write(PM, 0x58, 0x24, REG(PM + 0x24) | 0x1e2);
    protected_write(PM, 0x58, 0x30, REG(PM + 0x30) | BIT(4));
    protected_write(PM, 0x58, 0x34, REG(PM + 0x34) | BIT(0) | BIT(1) | BIT(4));
    protected_write(BPM, 0x18, 0x1c, REG(BPM + 0x1c) | BIT(16) | BIT(24));
    REG(SYSTICK + 4) = TICK_MASK;
    REG(SYSTICK + 8) = 0;
    REG(SYSTICK) = 5;
    keyboard_init();
}

enum {
    RCFAST_CONFIG = 0x48, RCFAST_ENABLE = BIT(0), RCFAST_TUNE = BIT(1),
    RCFAST_RANGE = 3u << 8, RCFAST_8_MHZ = 1u << 8, RCFAST_12_MHZ = 2u << 8,
    CLOCK_RCFAST = 5,
    FLASH_WAIT_STATE = BIT(6)
};

static void rcfast_write(uint32_t config)
{
    protected_write(SCIF, 0x18, RCFAST_CONFIG, config);
}

static bool wait_register(unsigned address, uint32_t mask, uint32_t expected,
                          unsigned milliseconds)
{
    uint32_t since = ce_board_ui_ticks();
    uint32_t cpu_since = ce_board_ticks();
    while ((REG(address) & mask) != expected) {
        if (ce_board_ui_ticks() - since >= CE_UI_CLOCK_HZ * milliseconds / 1000 ||
            ce_board_elapsed(cpu_since) >= CE_CLOCK_HZ * milliseconds / 1000 * 4)
            return false;
    }
    return true;
}

bool ce_board_benchmark_start(CeBoardClock *clock, unsigned mhz)
{
    if (mhz == 12 && (REG(BPM + 0x1c) & 3u) == 1)
        return false;

    protected_write(PM, 0x58, 0x30, REG(PM + 0x30) | BIT(2));
    uint32_t config = REG(SCIF + RCFAST_CONFIG);
    if (config & RCFAST_ENABLE) {
        rcfast_write(config & ~RCFAST_ENABLE);
        if (!wait_register(SCIF + RCFAST_CONFIG, RCFAST_ENABLE, 0, 50))
            return false;
    }
    config &= ~(RCFAST_RANGE | RCFAST_TUNE | RCFAST_ENABLE);
    if (mhz == 8)
        config |= RCFAST_8_MHZ;
    else if (mhz == 12)
        config |= RCFAST_12_MHZ;
    rcfast_write(config);
    rcfast_write(config | RCFAST_ENABLE);
    if (!wait_register(SCIF + RCFAST_CONFIG, RCFAST_ENABLE, RCFAST_ENABLE, 50))
        return false;

    clock->flash_control = REG(FLASH_FCR);
    REG(FLASH_FCR) = clock->flash_control | FLASH_WAIT_STATE;
    (void)REG(FLASH_FCR);
    protected_write(PM, 0x58, 0x00, CLOCK_RCFAST);
    __asm__ volatile("dsb\n\tisb" ::: "memory");
    clock->mhz = mhz;
    return true;
}

enum {
    SCIF_STATUS = 0x14, OSC0_CONTROL = 0x20, PLL0_CONTROL = 0x24,
    OSC0_READY = BIT(0), PLL0_LOCK = BIT(6), CLOCK_PLL0 = 2,
    GCCTRL9 = 0x98, GCLK_RCFAST = (5u << 8) | BIT(0),
    BPM_STATUS = 0x14, BPM_MODE = 0x1c,
    POWER_SCALE = 3, POWER_REQUEST = BIT(2), POWER_NO_HALT = BIT(3),
    POWER_READY = BIT(0), FLASH_COMMAND = 4, FLASH_STATUS = 8,
    FLASH_READY = BIT(0), FLASH_HIGH_SPEED = BIT(6)
};

static bool power_scale(unsigned scale)
{
    uint32_t mode = REG(BPM + BPM_MODE);
    if ((mode & (POWER_SCALE | POWER_REQUEST)) != scale)
        protected_write(BPM, 0x18, BPM_MODE,
                        (mode & ~POWER_SCALE) | scale | POWER_REQUEST | POWER_NO_HALT);
    return wait_register(BPM + BPM_MODE, POWER_SCALE | POWER_REQUEST, scale, 50) &&
           wait_register(BPM + BPM_STATUS, POWER_READY, POWER_READY, 50);
}

static bool flash_high_speed(bool enable)
{
    if (!wait_register(FLASH_FCR + FLASH_STATUS, FLASH_READY, FLASH_READY, 50))
        return false;
    if (!!(REG(FLASH_FCR + FLASH_STATUS) & FLASH_HIGH_SPEED) == enable)
        return true;
    REG(FLASH_FCR + FLASH_COMMAND) = 0xa5000000u | (enable ? 16u : 17u);
    return wait_register(FLASH_FCR + FLASH_STATUS, FLASH_READY | FLASH_HIGH_SPEED,
                         FLASH_READY | (enable ? FLASH_HIGH_SPEED : 0), 50);
}

static void pll_stop(CeBoardClock *clock)
{
    protected_write(SCIF, 0x18, PLL0_CONTROL, 0);
    if (clock->pll_internal)
        REG(SCIF + GCCTRL9) = 0;
    else
        protected_write(SCIF, 0x18, OSC0_CONTROL, 0);
    clock->pll_internal = false;
    clock->pll = false;
}

static CePllResult select_pll(CeBoardClock *clock)
{
    if (!wait_register(SCIF + SCIF_STATUS, PLL0_LOCK, PLL0_LOCK, 100)) {
        pll_stop(clock);
        return CE_PLL_LOCK_TIMEOUT;
    }

    clock->flash_high_speed = (REG(FLASH_FCR + FLASH_STATUS) & FLASH_HIGH_SPEED) != 0;
    CePllResult failure = CE_PLL_FLASH_TIMEOUT;
    if (flash_high_speed(true)) {
        failure = CE_PLL_POWER_TIMEOUT;
        if (power_scale(2)) {
            protected_write(PM, 0x58, 0x00, CLOCK_PLL0);
            __asm__ volatile("dsb\n\tisb" ::: "memory");
            if ((REG(PM) & 7u) == CLOCK_PLL0) {
                clock->mhz = clock->pll_internal ? 44 : 48;
                clock->pll = true;
                return CE_PLL_OK;
            }
            failure = CE_PLL_CLOCK_REJECTED;
        }
    }
    if (power_scale(0))
        flash_high_speed(clock->flash_high_speed);
    pll_stop(clock);
    return failure;
}

CePllResult ce_board_benchmark_pll(CeBoardClock *clock)
{
    /* Prefer the crystal-derived 48 MHz clock when OSC0 is populated. */
    protected_write(SCIF, 0x18, OSC0_CONTROL, 0x00010307);
    if (wait_register(SCIF + SCIF_STATUS, OSC0_READY, OSC0_READY, 100)) {
        protected_write(SCIF, 0x18, PLL0_CONTROL, 0x3f070111);
        return select_pll(clock);
    }
    pll_stop(clock);
    ce_board_benchmark_stop(clock);
    CePllResult result = CE_PLL_REFERENCE_FAILED;
    if (ce_board_benchmark_start(clock, 8)) {
        clock->pll_internal = true;
        /* 8 MHz × 11 / 2 allows for factory-trimmed RCFAST tolerance. */
        REG(SCIF + GCCTRL9) = GCLK_RCFAST;
        protected_write(SCIF, 0x18, PLL0_CONTROL, 0x3f0a0113);
        result = select_pll(clock);
        if (result == CE_PLL_OK)
            return result;
        ce_board_benchmark_stop(clock);
    }
    if (!ce_board_benchmark_start(clock, 12))
        return CE_PLL_BASE_CLOCK_FAILED;
    return result;
}

void ce_board_benchmark_stop(CeBoardClock *clock)
{
    if (!clock->mhz)
        return;
    protected_write(PM, 0x58, 0x00, 0);
    __asm__ volatile("dsb\n\tisb" ::: "memory");
    /* Keep the old source enabled while the switch settles. */
    uint32_t since = ce_board_ui_ticks(), cpu_since = ce_board_ticks();
    while (ce_board_ui_ticks() - since < 2 && ce_board_elapsed(cpu_since) < CE_CLOCK_HZ)
        ;
    if (clock->pll) {
        if (power_scale(0))
            flash_high_speed(clock->flash_high_speed);
        pll_stop(clock);
    }
    rcfast_write(REG(SCIF + RCFAST_CONFIG) & ~RCFAST_ENABLE);
    REG(FLASH_FCR) = clock->flash_control;
    clock->mhz = 0;
}

void ce_board_contacts(uint32_t raw[2])
{
    uint64_t contacts = 0;
    /* Give the column pull-ups time to settle even while math is boosted. */
    unsigned source = REG(PM) & 7u;
    unsigned settle = source == CLOCK_PLL0 ? 1280 : source == CLOCK_RCFAST ? 320 : 32;
    for (unsigned row = 0; row < 4; ++row) {
        unsigned pin = BIT(row + 3);
        REG(GPIO_C + ODER_SET) = pin;
        for (unsigned delay = 0; delay < settle; ++delay)
            __asm__ volatile("nop");
        unsigned a = ~REG(GPIO_A + PVR);
        unsigned b = ~REG(GPIO_B + PVR);
        unsigned c = ~REG(GPIO_C + PVR);
        REG(GPIO_C + ODER_CLEAR) = pin;
        unsigned columns = ((c >> 7) & 1) | ((a >> 6) & 2) |
            ((b >> 3) & 4) | ((b >> 1) & 8) | ((b << 4) & 16) |
            ((b << 3) & 96) | ((c << 5) & 128) |
            ((c << 7) & 256) | ((c << 9) & 512);
        contacts |= (uint64_t)columns << (row * 10);
    }
    raw[0] = ((uint32_t)contacts & ~BIT(ON_CONTACT)) |
             (ce_board_on_pressed() ? BIT(ON_CONTACT) : 0);
    raw[1] = (uint32_t)(contacts >> 32);
}

static bool wait_lcd_status(bool enabled)
{
    uint32_t since = ce_board_ticks();
    while (!!(REG(LCD + 0x0c) & LCD_STATUS_ENABLED) != enabled) {
        if (ce_board_elapsed(since) >= CE_CLOCK_HZ / 4)
            return false;
    }
    return true;
}

bool ce_board_lcd_enable(void)
{
    lcd_configure_pins();
    protected_write(PM, 0x58, 0x28, REG(PM + 0x28) | BIT(23));
    protected_write(BSCIF, 0x18, 0x24, REG(BSCIF + 0x24) | 0x85);
    REG(LCD) = LCD_DISABLE;
    if (!wait_lcd_status(false))
        return false;
    REG(LCD) = LCD_STOP_FRAME_COUNTERS;
    REG(LCD + 0x08) = (3u << 1) | (3u << 8);
    REG(LCD + 0x04) = 0x1a080000; /* 26 segments, 1/4 duty, stock contrast. */
    REG(LCD) = LCD_ENABLE;
    REG(LCD) = LCD_CLEAR;
    REG(LCD) = BIT(3); /* Start frame counter 0 for blinking. */
    return wait_lcd_status(true);
}

bool ce_board_lcd_disable(void)
{
    REG(LCD) = LCD_CLEAR;
    REG(LCD + 0x04) |= BIT(2);
    wait_ticks(CE_CLOCK_HZ * 6 / 100);
    REG(LCD) = LCD_DISABLE;
    return wait_lcd_status(false);
}

void ce_board_blink(bool enabled)
{
    if (enabled)
        REG(LCD + 0x38) = 0; /* Blink all segments using frame counter 0. */
    REG(LCD) = enabled ? BIT(11) : BIT(12);
}

/* Both AST sources are independent of the clock selected for the CPU. */
enum {
    AST_CONTROL = 0x00, AST_COUNTER = 0x04, AST_STATUS = 0x08,
    AST_IRQ_DISABLE = 0x14, AST_WAKE_ENABLE = 0x1c, AST_CLOCK = 0x40,
    AST_ENABLE = BIT(0), AST_CLOCK_ENABLE = BIT(0), AST_RC32K = BIT(8),
    AST_RCSYS = 0, AST_DIVIDE_BY_8 = 2u << 16,
    AST_BUSY = BIT(24), AST_CLOCK_BUSY = BIT(28)
};

static bool ast_ready(uint32_t mask)
{
    uint32_t start = ce_board_ticks();
    while (REG(AST + AST_STATUS) & mask)
        if (ce_board_elapsed(start) >= CE_CLOCK_HZ / 20)
            return false;
    return true;
}

void ce_board_ui_clock_stop(void)
{
    if (ast_ready(AST_BUSY)) {
        REG(AST + AST_CONTROL) = 0;
        ast_ready(AST_BUSY);
    }
}

static bool ast_start(uint32_t source, uint32_t prescaler)
{
    /* A cold AST needs its clock before counter writes can synchronize. */
    if (!ast_ready(AST_CLOCK_BUSY))
        return false;
    if (REG(AST + AST_CLOCK) != (source | AST_CLOCK_ENABLE)) {
        REG(AST + AST_CLOCK) &= ~AST_CLOCK_ENABLE;
        if (!ast_ready(AST_CLOCK_BUSY))
            return false;
        REG(AST + AST_CLOCK) = source;
        if (!ast_ready(AST_CLOCK_BUSY))
            return false;
        REG(AST + AST_CLOCK) = source | AST_CLOCK_ENABLE;
        if (!ast_ready(AST_CLOCK_BUSY))
            return false;
    }
    if (!ast_ready(AST_BUSY))
        return false;
    REG(AST + AST_CONTROL) = 0;
    if (!ast_ready(AST_BUSY))
        return false;
    REG(AST + AST_IRQ_DISABLE) = UINT32_MAX;
    REG(AST + AST_WAKE_ENABLE) = 0;
    if (!ast_ready(AST_BUSY))
        return false;
    REG(AST + AST_COUNTER) = 0;
    if (!ast_ready(AST_BUSY))
        return false;
    REG(AST + AST_CONTROL) = AST_ENABLE | prescaler;
    uint32_t start = ce_board_ticks();
    while (!ce_board_ui_ticks()) {
        if (ce_board_elapsed(start) >= CE_CLOCK_HZ / 20) {
            ce_board_ui_clock_stop();
            return false;
        }
    }
    return true;
}

unsigned ce_board_ui_clock_start(void)
{
    protected_write(PM, 0x58, 0x34, REG(PM + 0x34) | BIT(2));
    if (ast_start(AST_RC32K, 0))
        return CE_UI_CLOCK_HZ;
    if (ast_start(AST_RCSYS, AST_DIVIDE_BY_8))
        return CE_CLOCK_HZ / 8;
    return 0;
}

uint32_t ce_board_ui_ticks(void)
{
    return REG(AST + AST_COUNTER);
}
