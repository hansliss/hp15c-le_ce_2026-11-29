#include "runtime.h"
#include "progress.h"
#include "le_keyboard_scan.h"
#ifdef HP15C_BOARD_CE
#include "ce_board.h"
#else
#include "le_lcd_hw.h"
#endif
#include <stdbool.h>

#define REG(address) (*(volatile uint32_t *)(uintptr_t)(address))
#define PIOC UINT32_C(0xfffff800)
#define ROWS UINT32_C(0x3c000000)
#define INPUTS UINT32_C(0x3c7f)
#define ON_CONTACT 30
#define SST_CONTACT 10
#define MINUS_CONTACT 29
#define RADIX_CONTACT 37
#define STEP_DELAY_UNITS 512u
#define STEP_REPEAT_UNITS 160u
#define FACTORY_CONTACTS ((UINT32_C(1) << 25) | (UINT32_C(1) << ON_CONTACT))
#define FACTORY_SHIFT 1u  /* g is contact 32. */
#define RSTC_SR UINT32_C(0xfffffd04)
#define RSTC_WAKE_RESET (1u << 8)
#define KEYBOARD_WAKE_INPUTS UINT32_C(0x3ff)
#define IDLE_UNITS 1024u
#define PAUSE_UNITS 1024u
#define VIEW_UNITS 2048u
#define IDLE_BACKUP_FLAG (1u << 14)
#define SUPC_CR UINT32_C(0xfffffd10)
#define SUPC_MR UINT32_C(0xfffffd18)
#define SUPC_WUMR UINT32_C(0xfffffd1c)
#define SUPC_WUIR UINT32_C(0xfffffd20)
#define SUPC_KEY UINT32_C(0xa5000000)
#define SUPC_RETAIN_SRAM (1u << 17)
#define SUPC_FWUP_ENABLE 1u
#define SUPC_ENTER_BACKUP 4u
#define TC0 UINT32_C(0xfffa0000)
#define TC1 (TC0 + 0x40)
#define LCD_DISPLAY_MODE UINT32_C(0xfffb400c)
#ifdef HP15C_BOARD_CE
#define LCD_RAM CE_LCD_RAM
#else
#define LCD_RAM UINT32_C(0xfffb4200)
#endif

/* Main RC nominal 2 MHz, TC0 clock divided by two, 128 sweeps/s. */
#define SCAN_COMPARE UINT32_C(7812)
/* TC1 uses MCK / 128. At nominal 2 MHz this is a 200 ms compare. */
#define BUSY_COMPARE UINT32_C(3125)

#include "precision.h"
static uint64_t retained_memory[FC_RETAINED_BYTES / 8] __attribute__((section(".retained")));
static unsigned wide_precision __attribute__((section(".board_work")));
#define profile_record ((uint32_t *)retained_memory)
#define calculator (*(CalculatorFrontend *)(retained_memory + 1))
static bool fc_boot(CalculatorFrontend *state, Calculator *working)
{
    if (wide_precision)
        return wide_board_boot(state, working);
    else
        return classic_board_boot(state, working);
}

static void fc_checkpoint(CalculatorFrontend *state)
{
    if (wide_precision)
        wide_board_checkpoint(state);
    else
        classic_board_checkpoint(state);
}

static unsigned fc_execute(CalculatorFrontend *state, unsigned command, unsigned operand)
{
    if (wide_precision)
        return wide_board_execute(state, command, operand);
    else
        return classic_board_execute(state, command, operand);
}

static unsigned fc_edit(CalculatorFrontend *state, unsigned command, unsigned operand)
{
    if (wide_precision)
        return wide_board_edit(state, command, operand);
    else
        return classic_board_edit(state, command, operand);
}

static unsigned fc_delete(CalculatorFrontend *state)
{
    if (wide_precision)
        return wide_board_delete(state);
    else
        return classic_board_delete(state);
}

static unsigned fc_step(CalculatorFrontend *state)
{
    if (wide_precision)
        return wide_board_step(state);
    else
        return classic_board_step(state);
}

static bool fc_should_blink(const CalculatorFrontend *state)
{
    if (wide_precision)
        return wide_board_should_blink(state);
    else
        return classic_board_should_blink(state);
}

static unsigned fc_view_release(CalculatorFrontend *state, unsigned key)
{
    if (wide_precision)
        return wide_board_view_release(state, key);
    else
        return classic_board_view_release(state, key);
}

static unsigned fc_instruction(const CalculatorFrontend *state, unsigned offset, unsigned *command, unsigned *operand)
{
    if (wide_precision)
        return wide_board_instruction(state, offset, command, operand);
    else
        return classic_board_instruction(state, offset, command, operand);
}

static void fc_display(const CalculatorFrontend *state, char out[FC_DISPLAY_BYTES])
{
    if (wide_precision)
        wide_board_display(state, out);
    else
        classic_board_display(state, out);
}

static unsigned fc_contact(CalculatorFrontend *state, unsigned contact);

const char fc_firmware_version[] = FC_FIRMWARE_VERSION;
typedef struct {
    LeKeyboardScan scan;
    Calculator working;
#ifdef HP15C_BOARD_CE
    uint32_t scan_at, scan_ticks, busy_at, pause_at, view_at;
    bool run_timing, pll_failed, stop_requested;
    unsigned ast_hz;
    unsigned benchmark_mhz;
    CeBoardClock clock;
    uint32_t keyboard_at, run_at, run_ticks;
#else
    LeLcdHardware lcd;
#endif
    bool showing_running, timing_key;
    bool step_preview, backward_step;
    unsigned step_units;
} Board;

static Board *active_board __attribute__((section(".board_work")));

#ifndef HP15C_BOARD_CE
static uint32_t read_register(void *context, uint32_t address)
{
    (void)context;
    return REG(address);
}

static void write_register(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    REG(address) = value;
}

#endif

static void scan_contacts(LeKeyboardScan *scan, LeKeyboardResult *result)
{
#ifdef HP15C_BOARD_CE
    uint32_t raw[2];
    ce_board_contacts(raw);
    le_keyboard_scan_step(scan, raw[0], raw[1] & LE_KEY_VALID_HIGH, result);
#else
    uint32_t low = 0, high = 0;
    for (unsigned row = 4; row--;) {
        REG(PIOC + 0x14) = ROWS;
        REG(PIOC + 0x10) = UINT32_C(1) << (row + 26);
        /* Wait for the row to settle before sampling the column pull-ups. */
        for (volatile unsigned delay = 100; delay; --delay)
            ;
        uint32_t pins = REG(PIOC + 0x3c);
        uint32_t columns = ((pins & 127) << 2) | ((pins & 0x800) >> 2) |
                           ((pins & 0x3000) >> 12);
        high = (high << 10) | (low >> 22);
        low = (low << 10) | columns;
    }
    REG(PIOC + 0x10) = ROWS;
    low = ~low & ~(UINT32_C(1) << ON_CONTACT);
    if (!(REG(PIOC + 0x3c) & (UINT32_C(1) << 10)))
        low |= UINT32_C(1) << ON_CONTACT;
    le_keyboard_scan_step(scan, low, ~high & LE_KEY_VALID_HIGH, result);
#endif
}

/* Per-position electrodes a..g and decimal point, from the LE glass wiring. */
static const uint8_t electrodes[10][8] = {
    {3, 30, 55, 54, 28, 2, 29, 82},
    {4, 6, 57, 56, 31, 5, 32, 58},
    {8, 35, 60, 59, 33, 7, 34, 87},
    {9, 11, 62, 61, 36, 10, 37, 63},
    {13, 40, 65, 64, 38, 12, 39, 92},
    {14, 16, 67, 66, 41, 15, 42, 68},
    {18, 45, 70, 69, 43, 17, 44, 97},
    {19, 21, 72, 71, 46, 20, 47, 73},
    {23, 50, 75, 74, 48, 22, 49, 102},
    {24, 26, 77, 76, 51, 25, 52, 78},
};

static const uint8_t commas[10] = {81,84,86,89,91,94,96,99,101,104};

static unsigned glyph(char c)
{
    static const uint8_t digits[] = {0x3f,0x06,0x5b,0x4f,0x66,0x6d,0x7d,0x07,0x7f,0x6f};
    if (c >= '0' && c <= '9')
        return digits[c - '0'];
    switch (c) {
    case 'A': return 0x77;
    case 'B': return 0x7c;
    case 'C': return 0x39;
    case 'D': return 0x5e;
    case 'E': return 0x79;
    case 'H': return 0x76;
    case 'F': return 0x71;
    case 'h': return 0x74;
    case 'b': return 0x7c;
    case 'd': return 0x5e;
    case 'L': return 0x38;
    case 'I': return 0x30; /* Full-height left stem. */
    case 'P': return 0x73;
    case 'r': return 0x50;
    case 'o': return 0x5c;
    case 'u': return 0x1c;
#ifdef HP15C_BOARD_CE
    case 't': return 0x78;
#endif
    case 'n': return 0x54;
    case 'i': return 0x04;
    case 's': return 0x6d;
    case 'g': return 0x6f;
    case '-': return 0x40;
    default: return 0;
    }
}

#ifdef HP15C_BOARD_CE
#define lcd_word(group) (3 - (group))
#else
#define lcd_word(group) (group)
#endif

static void light(uint32_t words[4], unsigned segment)
{
    --segment;
    words[segment / 26] |= UINT32_C(1) << (segment % 26);
}

static void write_lcd_words(const uint32_t words[4])
{
    for (unsigned common = 0; common < 4; ++common)
        REG(LCD_RAM + 8 * lcd_word(common)) = words[common];
}

static void render_text(const char *text, bool diagnostic)
{
    uint32_t words[4] = {0};
    const char *cursor = text;
    if (*cursor == '-' && !(calculator.temporary_view == FC_VIEW_MEMORY)) {
        light(words, 80);
        ++cursor;
    }
    const char *exponent = 0;
    unsigned width = 0;
    for (const char *p = cursor; *p; ++p) {
        if (*p == 'e' && p[1] && (p[1] == '+' || p[1] == '-')) {
            exponent = p;
            break;
        }
        width += *p != '.' && *p != ',';
    }
    bool compact = diagnostic && width > 10;
    unsigned mantissa_width = 10;
    unsigned position = 0;
    if (exponent) {
        unsigned exponent_width = 0;
        for (const char *p = exponent + 1; *p; ++p)
            ++exponent_width;
        mantissa_width -= exponent_width;
    }
    while (*cursor && cursor != exponent) {
        char c = *cursor++;
        if (c == '.' && position) {
            light(words, electrodes[position - 1][7]);
        } else if (c == ',' && position) {
            light(words, electrodes[position - 1][7]);
            light(words, commas[position - 1]);
        } else if (!(compact && c == ' ') && position < mantissa_width &&
                   !(width > 10 && (((calculator.temporary_view == FC_VIEW_MEMORY) && c == ' ') ||
                                   (calculator.editing && c == '-')))) {
            /* Give the credit's lowercase n a full-height arch. */
            unsigned bits = diagnostic && c == 'n' ? 0x37 : glyph(c);
            for (unsigned bit = 0; bit < 7; ++bit)
                if (bits & (1u << bit))
                    light(words, electrodes[position][bit]);
            ++position;
        }
    }
    if (exponent) {
        position = mantissa_width;
        for (const char *p = exponent + 1; *p; ++p, ++position) {
            unsigned bits = glyph(*p);
            for (unsigned bit = 0; bit < 7; ++bit)
                if (bits & (1u << bit))
                    light(words, electrodes[position][bit]);
        }
    }
    if (!diagnostic && calculator.user_mode)
        light(words, 83);
    if (!diagnostic && calculator.shift)
        light(words, calculator.shift == 1 ? 85 : 88);
    if (!diagnostic && calculator.editing)
        light(words, 103);
    if (!diagnostic && calculator.calc->angle_mode != DEG) {
        light(words, 95);
        if (calculator.calc->angle_mode == GRAD)
            light(words, 93);
    }
    if (!diagnostic && calculator.calc->complex_mode)
        light(words, 100);
    write_lcd_words(words);
}

static void enable_lcd_blink(Board *board)
{
#ifdef HP15C_BOARD_CE
    (void)board;
    ce_board_blink(true);
#else
    static const uint32_t blank[4] = {0};
    le_lcd_hw_wait_frames(&board->lcd, 2);
    REG(LCD_DISPLAY_MODE) = 0x1906;
    le_lcd_hw_wait_frames(&board->lcd, 1);
    write_lcd_words(blank);
    REG(LCD_DISPLAY_MODE) = 0x1907;
#endif
}

static void stop_lcd_blink(Board *board)
{
#ifdef HP15C_BOARD_CE
    (void)board;
    ce_board_blink(false);
#else
    if (REG(LCD_DISPLAY_MODE)) {
        REG(LCD_DISPLAY_MODE) = 0;
        le_lcd_hw_wait_frames(&board->lcd, 1);
    }
#endif
}

static void render_running(Board *board)
{
    if (board->showing_running)
        return;
    /* Stock Nut running pattern on the LE glass. Digits 2–8 use
     * segments af, bfg, abf, abf, b, abf, abcdfg respectively. */
    static const uint32_t running_words[] = {2072408, 1319296, 786432, 0};
    board->showing_running = true;
    stop_lcd_blink(board);
    write_lcd_words(running_words);
    enable_lcd_blink(board);
}

#ifdef HP15C_BOARD_CE
enum { CLOCK_AUTO = 1 };

static void end_benchmark(Board *board)
{
    ce_board_benchmark_stop(&board->clock);
}

static void begin_benchmark(Board *board, unsigned speed)
{
    if (!speed || !board->ast_hz || board->clock.mhz == speed)
        return;
    end_benchmark(board);
    ce_board_benchmark_start(&board->clock, speed);
}

static void begin_key_clock(Board *board)
{
    if (!board->clock.mhz)
        begin_benchmark(board, board->benchmark_mhz == CLOCK_AUTO ? 4 : board->benchmark_mhz);
}

static void update_run_clock(Board *board)
{
    if (!board->ast_hz)
        return;
    if (board->benchmark_mhz != CLOCK_AUTO) {
        begin_benchmark(board, board->benchmark_mhz);
        return;
    }
    uint32_t now = ce_board_ui_ticks();
    if (!board->run_timing) {
        board->run_at = now;
        board->run_timing = true;
        begin_benchmark(board, 12);
    }
#ifdef HP15C_CE_EXPERIMENTAL_PLL
    if (board->clock.mhz == 12 && !board->pll_failed &&
        now - board->run_at >= 5u * board->ast_hz - board->run_ticks)
        board->pll_failed = ce_board_benchmark_pll(&board->clock) != CE_PLL_OK;
#endif
}

static void stop_run_clock(Board *board)
{
    if (!board->run_timing)
        return;
    if (calculator.run.status == FC_TIMED_PAUSE) {
        uint32_t elapsed = ce_board_ui_ticks() - board->run_at;
        uint32_t remaining = 5u * board->ast_hz - board->run_ticks;
        board->run_ticks += elapsed < remaining ? elapsed : remaining;
    } else {
        board->run_ticks = 0;
        board->pll_failed = false;
    }
    board->run_timing = false;
    end_benchmark(board);
}

static uint32_t ui_ticks(const Board *board)
{
    return board->ast_hz ? ce_board_ui_ticks() : ce_board_ticks();
}

static uint32_t ui_elapsed(const Board *board, uint32_t since)
{
    return board->ast_hz ? ce_board_ui_ticks() - since : ce_board_elapsed(since);
}

static unsigned ui_clock_hz(const Board *board)
{
    return board->ast_hz ? board->ast_hz : CE_CLOCK_HZ;
}
#endif

void fc_board_progress(void)
{
    Board *board = active_board;
#ifdef HP15C_BOARD_CE
    if (!calculator.numerical && calculator.run.status == FC_RUNNING && ce_board_on_pressed())
        board->stop_requested = true;
    if (board->benchmark_mhz == CLOCK_AUTO &&
        (calculator.numerical || calculator.run.status == FC_RUNNING))
        update_run_clock(board);
#endif
    if (board->timing_key && !board->showing_running &&
        !calculator.numerical && calculator.run.status != FC_RUNNING &&
#ifdef HP15C_BOARD_CE
        ui_elapsed(board, board->busy_at) >= ui_clock_hz(board) / 5)
#else
        (REG(TC1 + 0x20) & 0x10))
#endif
        render_running(board);
}

static void dispatch_key(Board *board, unsigned key)
{
    bool timed = !calculator.editing && calculator.run.status != FC_RUNNING &&
                 calculator.run.status != FC_TIMED_PAUSE;
    if (timed) {
#ifdef HP15C_BOARD_CE
        board->busy_at = ui_ticks(board);
#else
        (void)REG(TC1 + 0x20); /* Clear any compare left by the previous key. */
        REG(TC1) = 5;
#endif
        board->timing_key = true;
    }
#ifdef HP15C_BOARD_CE
    if (timed)
        begin_key_clock(board);
#endif
    fc_contact(&calculator, key);
#ifdef HP15C_BOARD_CE
    if (calculator.run.status != FC_RUNNING)
        stop_run_clock(board);
    if (calculator.run.status != FC_RUNNING && calculator.run.status != FC_TIMED_PAUSE) {
        board->run_ticks = 0;
        board->pll_failed = false;
    }
#endif
    if (timed) {
        board->timing_key = false;
#ifndef HP15C_BOARD_CE
        REG(TC1) = 2;
#endif
    }
}

static void render(Board *board)
{
    bool running = !calculator.error &&
                   (calculator.numerical || calculator.run.status == FC_RUNNING);
    if (running) {
        render_running(board);
        return;
    }
    board->showing_running = false;

    /* Refresh the normal frame before freezing it in the controller's
     * display buffer. The user RAM then supplies the alternate blank frame. */
    stop_lcd_blink(board);
    char text[FC_DISPLAY_BYTES];
    if (board->step_preview && !calculator.editing && !calculator.error) {
        unsigned position = calculator.run.pc;
        if (!board->backward_step) {
            unsigned command, operand;
            unsigned width = fc_instruction(&calculator, position, &command, &operand);
            position = width ? position + width : 0;
        }
        fc_display_program(&calculator, position, text);
    } else {
        fc_display(&calculator, text);
    }
    render_text(text, false);
    if (!board->step_preview && fc_should_blink(&calculator))
        enable_lcd_blink(board);
}

#ifdef HP15C_BOARD_CE
static bool scan_due(void)
{
    Board *board = active_board;
    if (ui_elapsed(board, board->scan_at) < board->scan_ticks)
        return false;
    board->scan_at = ui_ticks(board);
    return true;
}
#else
#define scan_due() (REG(TC0 + 0x20) & 0x10)
#endif

bool fc_board_numerical_poll(bool started)
{
#ifdef HP15C_BOARD_CE
    if (active_board->benchmark_mhz == CLOCK_AUTO)
        update_run_clock(active_board);
#endif
    if (started)
        render(active_board);
    if (!scan_due())
        return true;
    LeKeyboardResult keys;
    scan_contacts(&active_board->scan, &keys);
    return !(keys.pressed[0] | keys.pressed[1]);
}

static void configure_keyboard(LeKeyboardScan *scan, const LeKeyboardProfile *profile)
{
    le_keyboard_scan_configure(scan, profile);
#ifdef HP15C_BOARD_CE
    active_board->scan_at = ui_ticks(active_board);
    active_board->scan_ticks = ui_clock_hz(active_board) * profile->timer_units / 1024u;
#else
    REG(TC0) = 2;
    REG(TC0 + 0x1c) = SCAN_COMPARE * profile->timer_units / LE_KEY_SCAN_TIMER_UNITS;
    REG(TC0) = 5;
#endif
}

static LeKeyboardResult diagnostic_key(LeKeyboardScan *scan, bool release_only)
{
    LeKeyboardResult keys;
    bool released = false;
    for (;;) {
        if (!scan_due())
            continue;
        scan_contacts(scan, &keys);
        if (!(keys.activity[0] | keys.activity[1])) {
            if (release_only)
                return keys;
            released = true;
        }
        if (released && (keys.pressed[0] | keys.pressed[1]))
            return keys;
    }
}

static unsigned single_key(const LeKeyboardResult *keys)
{
    for (unsigned key = 0; key < 40; ++key) {
        unsigned bank = key >> 5;
        if (!keys->activity[bank ^ 1] &&
            keys->activity[bank] == (1u << (key & 31)) &&
            keys->pressed[bank] == keys->activity[bank])
            return key;
    }
    return 40;
}

static void diagnostic_pattern(uint32_t pattern)
{
    for (unsigned common = 0; common < 4; ++common)
        REG(LCD_RAM + 8 * common) = pattern;
}

static void lcd_test(LeKeyboardScan *scan)
{
    static const uint32_t patterns[] = {0x3ffffff, 0x2aaaaaa, 0x1555555};
    unsigned pattern = 0;
    do {
        diagnostic_pattern(patterns[pattern]);
        pattern = (pattern + 1) % 3;
        LeKeyboardResult keys = diagnostic_key(scan, false);
        if (single_key(&keys) != 22)  /* R down steps through the LCD patterns. */
            return;
    } while (true);
}

static void diagnostic_hex(char *text, unsigned digits, uint32_t value)
{
    static const char glyphs[] = "0123456789AbCdEF";
    while (digits) {
        text[--digits] = glyphs[value & 15];
        value >>= 4;
    }
}

static void checksum_test(LeKeyboardScan *scan)
{
#ifdef HP15C_BOARD_CE
    const volatile uint8_t *flash = (const volatile uint8_t *)0x4000;
    const unsigned end = 112 * 1024 - 17;
    unsigned sum = 0;
    for (unsigned offset = 0; offset < 112 * 1024; ++offset)
        sum += flash[offset];
    unsigned seal = flash[end];
    unsigned crc = (sum - seal) & 255;
    crc |= crc << 8;
    seal |= seal << 8;
#else
    const volatile uint8_t *flash = (const volatile uint8_t *)0x100000;
    const unsigned end = 0x20000 - 2;
    uint16_t crc = 0xffff;
    for (unsigned offset = 0; offset < end; ++offset) {
        unsigned byte = (crc >> 8) ^ flash[offset];
        byte ^= byte >> 4;
        crc = (crc << 8) ^ (byte << 12) ^ (byte << 5) ^ byte;
    }
    unsigned seal = flash[end] | (unsigned)flash[end + 1] << 8;
#endif
    char checksum[] = "ChE-0000 h";
    diagnostic_hex(checksum + 4, 4, crc);
    render_text(seal == crc ? checksum : "Error 4", true);

    diagnostic_key(scan, false);
    render_text(fc_firmware_version, true);
    diagnostic_key(scan, false);
    render_text("HAns LIss", true);
    diagnostic_key(scan, false);
}

static void keyboard_test(LeKeyboardScan *scan)
{
    /* Glass electrodes extinguished by each contact in the stock diagnostic. */
    static const uint8_t segments[40][4] = {
        {2, 3}, {30, 5, 4}, {6, 7, 8}, {35, 10, 9}, {11, 12, 13},
        {40, 15, 14}, {16, 17, 18}, {45, 20, 19}, {21, 22, 23}, {50, 25, 24},
        {80, 28, 29}, {31, 32}, {33, 34}, {36, 37}, {38, 39},
        {41, 42}, {43, 44}, {46, 47}, {48, 49}, {51, 52},
        {54, 55, 82, 81}, {56, 57, 58, 84}, {59, 60, 87, 86}, {61, 62, 63, 89},
        {64, 65, 92, 91}, {66, 67, 68, 94}, {69, 70, 97, 96}, {71, 72, 73, 99},
        {74, 75, 102, 101}, {76, 77, 78, 104}, {26, 79}, {83}, {85}, {88, 90},
        {93}, {0}, {95}, {98}, {100}, {103},
    };
    uint32_t seen[2] = {0, 0};
    diagnostic_pattern(0x3ffffff);
    do {
        LeKeyboardResult keys = diagnostic_key(scan, false);
        for (unsigned key = 0; key < 40; ++key) {
            unsigned bank = key >> 5;
            uint32_t mask = 1u << (key & 31);
            if (!(keys.pressed[bank] & mask))
                continue;
            seen[bank] |= mask;
            for (unsigned i = 0; i < 4 && segments[key][i]; ++i) {
                unsigned segment = segments[key][i] - 1;
                REG(LCD_RAM + 8 * lcd_word(segment / 26)) &= ~(1u << (segment % 26));
            }
        }
    } while (seen[0] != UINT32_MAX || seen[1] != LE_KEY_VALID_HIGH);
    diagnostic_key(scan, false);
}

static void profile_menu(LeKeyboardScan *scan, LeKeyboardProfile *profile)
{
    LeKeyboardProfile working = *profile;
    unsigned selected = 0;
    render_text("70.00000000", true);
    for (;;) {
        LeKeyboardResult keys = diagnostic_key(scan, false);
        unsigned key = single_key(&keys);
        if (key == ON_CONTACT)
            return;
        if (key == 25) {
            diagnostic_key(scan, true);
            *profile = working;
            uint32_t encoded = le_keyboard_profile_encode(profile);
            profile_record[0] = encoded;
            profile_record[1] = ~encoded;
            configure_keyboard(scan, profile);
            return;
        }
        if (key == 16) {
            working = le_keyboard_profile_default();
            selected = 0;
            render_text("74.00000000", true);
        } else if (key >= 26 && key <= 28) {
            unsigned field = key - 25;
            if (selected == field)
                le_keyboard_profile_next(&working, field);
            selected = field;
            char page[] = "70.00000000";
            page[1] += field;
            unsigned value = le_keyboard_profile_value(&working, field);
            page[9] += value / 10;
            page[10] += value % 10;
            render_text(page, true);
        }
    }
}

#ifdef HP15C_BOARD_CE
static void pll_diagnostic(Board *board)
{
    CePllResult result = board->ast_hz ? CE_PLL_BASE_CLOCK_FAILED : CE_PLL_TIMER_UNAVAILABLE;
    unsigned mhz = 0;
    if (board->ast_hz && ce_board_benchmark_start(&board->clock, 12)) {
#ifdef HP15C_CE_EXPERIMENTAL_PLL
        result = ce_board_benchmark_pll(&board->clock);
#else
        result = CE_PLL_OK;
#endif
        if (result == CE_PLL_OK) {
            /* Measure CPU cycles over nominally 1/64 second of AST time. */
            uint32_t wall = ce_board_ui_ticks();
            uint32_t cpu = ce_board_ticks();
            while (ce_board_ui_ticks() - wall < board->ast_hz / 64 && ce_board_elapsed(cpu) < 2000000)
                ;
            mhz = (ce_board_elapsed(cpu) + 7812) / 15625;
            if (board->ast_hz != CE_UI_CLOCK_HZ)
                result = CE_PLL_TIMER_USING_RCSYS;
        }
        end_benchmark(board);
    }
#ifdef HP15C_CE_EXPERIMENTAL_PLL
    char text[] = "48. 000.00";
#else
    char text[] = "12. 000.00";
#endif
    text[6] += result;
    text[8] += mhz / 10 % 10;
    text[9] += mhz % 10;
    render_text(text, true);
    diagnostic_key(&board->scan, false);
}

static void speed_menu(LeKeyboardScan *scan)
{
    Board *board = active_board;
    unsigned mhz = board->benchmark_mhz;
    for (;;) {
        render_text(mhz == CLOCK_AUTO ? "5. Auto" : mhz == 12 ? "5. 12" :
                    mhz == 4 ? "5. 4" : "5. 0.115", true);
        LeKeyboardResult keys = diagnostic_key(scan, false);
        switch (single_key(&keys)) {
        case 26: pll_diagnostic(board); break;
        case 17: mhz = mhz == 0 ? 4 : mhz == 4 ? 12 : mhz == 12 ? CLOCK_AUTO : 0; break;
        case 25:
            diagnostic_key(scan, true);
            if (mhz && (!board->ast_hz ||
                        !ce_board_benchmark_start(&board->clock, mhz == CLOCK_AUTO ? 12 : mhz))) {
                render_text("Error 1", true);
                diagnostic_key(scan, false);
                return;
            }
            if (mhz)
                end_benchmark(board);
            board->benchmark_mhz = mhz;
            return;
        case ON_CONTACT: return;
        }
    }
}
#endif


enum { SELECT_10 = 0x5031303f, SELECT_34 = 0x5033343f };

static void select_precision(void)
{
    uint32_t tag = calculator.signature;
    wide_precision = tag == FC_WIDE_SIGNATURE || tag == SELECT_34;
}

static bool precision_menu(LeKeyboardScan *scan)
{
    bool wide = wide_precision;
    for (;;) {
        render_text(wide ? "6. 34" : "6. 10", true);
        LeKeyboardResult keys = diagnostic_key(scan, false);
        switch (single_key(&keys)) {
        case 18:
            wide = !wide;
            break;
        case 25:
            diagnostic_key(scan, true);
            if (wide == wide_precision)
                return false;
            calculator.signature = wide ? SELECT_34 : SELECT_10;
            return true;
        case ON_CONTACT:
            return false;
        }
    }
}
static bool factory_menu(LeKeyboardScan *scan, LeKeyboardProfile *profile)
{
    for (;;) {
#ifdef HP15C_BOARD_CE
        render_text("1.L 2.C 3.H 4.P 5 6", true);
#else
        render_text("1.L 2.C 3.H 4.P 6", true);
#endif
        LeKeyboardResult keys = diagnostic_key(scan, false);
        switch (single_key(&keys)) {
        case 26: lcd_test(scan); break;
        case 27: checksum_test(scan); break;
        case 28: keyboard_test(scan); break;
        case 16: profile_menu(scan, profile); break;
#ifdef HP15C_BOARD_CE
        case 17: speed_menu(scan); break;
#endif
        case 18:
            if (precision_menu(scan))
                return true;
            break;
        case ON_CONTACT:
            diagnostic_key(scan, true);
            return false;
        }
    }
}

#ifdef HP15C_BOARD_CE
static bool factory_chord(const uint32_t contacts[2], bool woke)
{
    const uint32_t on = UINT32_C(1) << ON_CONTACT;
    /* After RETENTION, ON is the wake source even if already released. */
    return contacts[1] == FACTORY_SHIFT &&
           (contacts[0] == FACTORY_CONTACTS ||
            (woke && contacts[0] == (FACTORY_CONTACTS & ~on)));
}
#endif

static bool apply_power_chord(Board *board, const uint32_t contacts[2], bool woke)
{
    const uint32_t on = UINT32_C(1) << ON_CONTACT;
    if (!(contacts[0] & on) && !woke)
        return false;
    uint32_t low = contacts[0] & ~on;
    if (low == (UINT32_C(1) << MINUS_CONTACT) && !contacts[1]) {
        calculator.signature = 0;
        fc_boot(&calculator, &board->working);
        calculator.error = FC_POWER;
    } else if (!low && contacts[1] == (UINT32_C(1) << (RADIX_CONTACT - 32))) {
        calculator.user_flags ^= FC_COMMA_RADIX;
    } else {
        return false;
    }
    return true;
}

#ifndef HP15C_BOARD_CE
static void enter_backup(bool idle)
{
    /* The scanner leaves all rows driven low between sweeps. */
    REG(SUPC_WUMR) = SUPC_FWUP_ENABLE;
    REG(SUPC_WUIR) = idle ? KEYBOARD_WAKE_INPUTS : 0;
    if (idle && (REG(PIOC + 0x3c) & INPUTS) != INPUTS)
        return;
    fc_checkpoint(&calculator);
    REG(TC0) = 2;
    if (idle)
        calculator.user_flags |= IDLE_BACKUP_FLAG;
    REG(SUPC_MR) = REG(SUPC_MR) | SUPC_KEY | SUPC_RETAIN_SRAM;
    /* Commit retained runtime writes before cutting the core rail. */
    __asm__ volatile("" ::: "memory");
    REG(SUPC_CR) = SUPC_KEY | SUPC_ENTER_BACKUP;
    for (;;)
        ;
}

#endif

void fc_board_run(void)
{
    select_precision();
#ifdef HP15C_BOARD_CE
    Board board;
    bool woke = false;
#ifdef HP15C_CE_EXPERIMENTAL_PLL
    unsigned benchmark_mhz = CLOCK_AUTO;
#else
    unsigned benchmark_mhz = 0;
#endif
    ce_board_init();
restart:
    board = (Board){.benchmark_mhz = benchmark_mhz};
    uint32_t wake_contacts[2];
    ce_board_contacts(wake_contacts);
    /* LCD startup can outlast a short ON press. Capture the chord first. */
    bool factory_requested = factory_chord(wake_contacts, woke);
#else
    Board board = {.lcd = {0, read_register, write_register}};
#endif
    active_board = &board;
    LeKeyboardScan *scan = &board.scan;
    bool powering_off = false;
#ifdef HP15C_BOARD_CE
    bool on_armed = false;
#else
    bool woke = (REG(RSTC_SR) & (7u << 8)) == RSTC_WAKE_RESET;
    bool on_armed = woke && (calculator.user_flags & IDLE_BACKUP_FLAG);
    calculator.user_flags &= ~IDLE_BACKUP_FLAG;
    unsigned idle_units = 0;
#endif
    bool swallow_chord = false;

#ifndef HP15C_BOARD_CE
    REG(0xfffffc30) = 1;
    while (!(REG(0xfffffc68) & 8))
        ;
    /* The diagnostic image polls throughout long calculations. */
    REG(0xfffffd54) = 1u << 15;
    REG(0xfffffc10) = (1u << 4) | (1u << 12) | (1u << 13);
    REG(PIOC + 0x00) = INPUTS | ROWS;
    REG(PIOC + 0x14) = INPUTS | ROWS;
    REG(PIOC + 0x60) = ROWS;
    REG(PIOC + 0x64) = INPUTS;
    REG(PIOC + 0x34) = ROWS;
    REG(TC0 + 0x04) = 0xc000;
    REG(TC0 + 0x1c) = SCAN_COMPARE;
    REG(TC0) = 5;
    REG(TC1) = 2;
    REG(TC1 + 0x04) = 0xc003; /* Waveform mode, up to RC, MCK / 128. */
    REG(TC1 + 0x1c) = BUSY_COMPARE;

#endif

    bool clean = fc_boot(&calculator, &board.working);
    if (clean)
        calculator.error = FC_POWER;
    LeKeyboardProfile profile = le_keyboard_profile_default();
    if (!clean)
        le_keyboard_profile_decode(profile_record[0], profile_record[1], &profile);
    else
        profile_record[0] = profile_record[1] = 0;
    unsigned view_units = 0;
#ifdef HP15C_BOARD_CE
    ce_board_lcd_enable();
    board.ast_hz = ce_board_ui_clock_start();
#else
    unsigned pause_units = PAUSE_UNITS;
    le_lcd_hw_enable(&board.lcd, 0);
    REG(LCD_DISPLAY_MODE) = 0;
#endif
    configure_keyboard(scan, &profile);
    LeKeyboardResult startup_keys;
    scan_contacts(scan, &startup_keys);
#ifdef HP15C_BOARD_CE
    if (factory_requested || factory_chord(scan->raw, woke)) {
#else
    if (scan->raw[0] == FACTORY_CONTACTS && scan->raw[1] == FACTORY_SHIFT) {
#endif
        if (factory_menu(scan, &profile)) {
#ifdef HP15C_BOARD_CE
            if (board.ast_hz)
                ce_board_ui_clock_stop();
            benchmark_mhz = board.benchmark_mhz;
            woke = false;
            select_precision();
            goto restart;
#else
            // Re-enter through startup to reset SP after changing layouts.
            extern _Noreturn void _start(void);
            _start();
#endif
        }
#ifdef HP15C_BOARD_CE
        benchmark_mhz = board.benchmark_mhz;
#endif
        if (woke && !on_armed) {
#ifdef HP15C_BOARD_CE
            if (ce_board_lcd_disable()) {
                fc_checkpoint(&calculator);
                if (board.ast_hz)
                    ce_board_ui_clock_stop();
                ce_board_sleep();
                goto restart;
            }
            ce_board_lcd_enable();
#else
            le_lcd_hw_disable(&board.lcd);
            enter_backup(false);
#endif
        }
    }
#ifdef HP15C_BOARD_CE
    swallow_chord = apply_power_chord(&board, wake_contacts, woke) ||
                    apply_power_chord(&board, scan->raw, woke);
#endif
    configure_keyboard(scan, &profile);
    render(&board);
    for (;;) {
        bool changed = false;
        if (scan_due()) {
            uint32_t before[2] = {scan->stable[0], scan->stable[1]};
            LeKeyboardResult keys;
            scan_contacts(scan, &keys);
            const uint32_t on = 1u << ON_CONTACT;
            if (!on_armed && (keys.activity[0] & on) && !swallow_chord) {
                swallow_chord = apply_power_chord(&board, scan->raw, false);
                if (swallow_chord)
                    render(&board);
            }
            if (swallow_chord) {
                if (!(keys.activity[0] | keys.activity[1])) {
                    swallow_chord = false;
                    on_armed = true;
                }
                continue;
            }
            if (!(keys.activity[0] & on)) {
                if (powering_off) {
#ifdef HP15C_BOARD_CE
                    fc_checkpoint(&calculator);
                    if (board.ast_hz)
                        ce_board_ui_clock_stop();
                    ce_board_sleep();
                    woke = true;
                    goto restart;
#else
                    enter_backup(false);
#endif
                }
                on_armed = true;
            }
            if (powering_off)
                continue;
#ifdef HP15C_BOARD_CE
            if (((keys.activity[0] & ~on) || keys.activity[1]) &&
                calculator.run.status != FC_TIMED_PAUSE) {
                begin_key_clock(&board);
                board.keyboard_at = ui_ticks(&board);
            }
            if (view_units && calculator.temporary_view &&
                ui_elapsed(&board, board.view_at) >= ui_clock_hz(&board) * view_units / 1024u) {
                view_units = 0;
                calculator.temporary_view = FC_VIEW_NONE;
                changed = true;
            }
#else
            if (view_units > profile.timer_units) {
                view_units -= profile.timer_units;
            } else if (view_units && calculator.temporary_view) {
                view_units = 0;
                calculator.temporary_view = FC_VIEW_NONE;
                changed = true;
            }
#endif
#ifndef HP15C_BOARD_CE
            if (keys.activity[0] || keys.activity[1] || calculator.temporary_view ||
                calculator.run.status == FC_RUNNING ||
                calculator.run.status == FC_TIMED_PAUSE)
                idle_units = 0;
            else if ((idle_units += profile.timer_units) >= IDLE_UNITS) {
                enter_backup(true);
                idle_units = 0;
            }
#endif
            if (board.step_preview) {
                bool held = (scan->stable[0] & (1u << SST_CONTACT)) != 0;
                if (!held) {
                    board.step_preview = false;
                    if (!calculator.editing && !board.backward_step)
                        fc_contact(&calculator, SST_CONTACT);
                    changed = true;
                } else if (calculator.editing) {
                    if (board.step_units > profile.timer_units)
                        board.step_units -= profile.timer_units;
                    else {
                        calculator.shift = board.backward_step ? 2 : 0;
                        fc_contact(&calculator, SST_CONTACT);
                        board.step_units = STEP_REPEAT_UNITS;
                        changed = true;
                    }
                }
            }
            for (unsigned key = 0; key < 40; ++key) {
                unsigned bank = key >> 5;
                uint32_t bit = UINT32_C(1) << (key & 31);
                if (((before[bank] & ~scan->stable[bank]) & bit) &&
                    fc_view_release(&calculator, key)) {
                    view_units = VIEW_UNITS;
#ifdef HP15C_BOARD_CE
                    board.view_at = ui_ticks(&board);
#endif
                }
                if (!(keys.pressed[bank] & bit))
                    continue;
                if (key == ON_CONTACT && !on_armed)
                    continue;
                if (key == ON_CONTACT && calculator.run.status != FC_RUNNING &&
                    calculator.run.status != FC_TIMED_PAUSE) {
                    powering_off = true;
                    calculator.user_flags &= ~FC_OVERFLOW_FLAG;
#ifdef HP15C_BOARD_CE
                    end_benchmark(&board);
                    if (!ce_board_lcd_disable()) {
                        powering_off = false;
                        ce_board_lcd_enable();
                        changed = true;
                    }
#else
                    le_lcd_hw_disable(&board.lcd);
#endif
                    break;
                } else {
                    if (!wide_precision || key != 31 || !fc_mantissa_view(calculator.temporary_view))
                        view_units = 0;
                    bool step = key == SST_CONTACT && calculator.shift != 1 &&
                                !calculator.prefix && !calculator.error &&
                                calculator.run.status != FC_RUNNING &&
                                calculator.run.status != FC_TIMED_PAUSE;
                    if (step) {
                        board.step_preview = true;
                        board.backward_step = calculator.shift == 2;
                        board.step_units = STEP_DELAY_UNITS;
                    }
                    if (!step || calculator.editing || board.backward_step)
                        dispatch_key(&board, key);
                    changed = true;
                }
            }
#ifndef HP15C_BOARD_CE
            if (calculator.run.status == FC_TIMED_PAUSE) {
                if (pause_units > profile.timer_units)
                    pause_units -= profile.timer_units;
                else {
                    calculator.run.status = FC_RUNNING;
                    changed = true;
                }
            }
#endif
        }
#ifdef HP15C_BOARD_CE
        if (calculator.run.status == FC_TIMED_PAUSE &&
            ui_elapsed(&board, board.pause_at) >= ui_clock_hz(&board)) {
            calculator.run.status = FC_RUNNING;
            changed = true;
        }
#endif
        if (changed && !powering_off)
            render(&board);
#ifdef HP15C_BOARD_CE
        /* Keep scan, key handling and LCD rendering fast across a typing burst. */
        if (board.clock.mhz && calculator.run.status != FC_RUNNING &&
            (calculator.run.status == FC_TIMED_PAUSE ||
             ui_elapsed(&board, board.keyboard_at) >= board.ast_hz / 8))
            end_benchmark(&board);
#endif
        if (!powering_off && calculator.run.status == FC_RUNNING) {
#ifdef HP15C_BOARD_CE
            update_run_clock(&board);
#endif
#ifdef HP15C_BOARD_CE
            if (!board.stop_requested && !ce_board_on_pressed())
                fc_step(&calculator);
            if (board.stop_requested || ce_board_on_pressed()) {
                calculator.run.status = FC_PAUSED;
                board.stop_requested = false;
                on_armed = false;
            }
#else
            fc_step(&calculator);
#endif
#ifdef HP15C_BOARD_CE
            if (calculator.run.status != FC_RUNNING) {
                stop_run_clock(&board);
                end_benchmark(&board);
            }
#endif
            if (calculator.run.status != FC_RUNNING)
                render(&board);
            if (calculator.run.status == FC_TIMED_PAUSE) {
#ifdef HP15C_BOARD_CE
                board.pause_at = ui_ticks(&board);
#else
                pause_units = PAUSE_UNITS;
#endif
            }
        }
    }
}

#include "frontend.inc"
