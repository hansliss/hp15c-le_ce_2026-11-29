#include "engine_names.h"
#include "precision.h"

static void copy_text(char *out, const char *text)
{
    while ((*out++ = *text++))
        ;
}

static int engineering_exponent(int exponent)
{
    int remainder = exponent % 3;
    return exponent - (remainder < 0 ? remainder + 3 : remainder);
}

#ifndef FEASIBILITY_DECIMAL34
static void mantissa_digits(Decimal value, char digits[10])
{
    uint64_t magnitude = value.mantissa < 0 ? -(uint64_t)value.mantissa : (uint64_t)value.mantissa;
    for (unsigned i = 10; i--;) {
        digits[i] = '0' + magnitude % 10;
        magnitude /= 10;
    }
}
#endif

static void display_number(const FeasibleCalculator *state, Decimal value, char *out)
{
#ifdef FEASIBILITY_DECIMAL34
    char digits[11];
    Decimal34 wide;
    const FcStoredValue *value_cell = state->temporary_view == FC_VIEW_IMAGINARY
                                      ? &state->snapshot.imaginary[0] : &state->snapshot.stack[0];
    d34_unpack(&wide, value_cell);
    for (unsigned i = 0; i < sizeof(digits); ++i)
        digits[i] = '0' + wide.digit[i];
    int exponent = wide.digit[0] ? wide.exponent : 0;
    value.mantissa = wide.digit[0] ? (wide.negative ? -1 : 1) : 0;
#else
    char digits[10];
    mantissa_digits(value, digits);
    int exponent = value.mantissa ? value.scale + 9 : 0;
#endif
    unsigned precision = state->calc->fix_digits;
    char radix = state->user_flags & FC_COMMA_RADIX ? ',' : '.';
    unsigned format = state->format;
    int fixed_digits = exponent + 1 + (int)precision;
    if (!format && (fixed_digits > 10 || (value.mantissa && (fixed_digits < 0 ||
                    (!fixed_digits && digits[0] < '5')))))
        format = 1;

    int printed_exponent = format == 2 ? engineering_exponent(exponent) : format == 1 ? exponent : 0;
    int whole = exponent - printed_exponent + 1;
    int keep = format ? 1 + (int)precision : whole + (int)precision;
    if (keep <= 0) {
        if (!keep && digits[0] >= '5') {
            digits[0] = '1';
            ++whole;
        } else {
            digits[0] = '0';
        }
        for (unsigned i = 1; i < 10; ++i)
            digits[i] = '0';
    } else if (keep < (int)sizeof(digits) && digits[keep] >= '5') {
        int i = keep;
        while (i && digits[i - 1] == '9')
            digits[--i] = '0';
        if (i) {
            ++digits[i - 1];
        } else {
            if (exponent == 99) {
                if (value.mantissa < 0)
                    *out++ = '-';
                copy_text(out, "9.999999e+99");
                out[1] = radix;
                return;
            }
            digits[0] = '1';
            for (unsigned j = keep; j < sizeof(digits); ++j)
                digits[j] = '0';
            ++exponent;
            printed_exponent = format == 2 ? engineering_exponent(exponent) : format == 1 ? exponent : 0;
            whole = exponent - printed_exponent + 1;
            if (!format && whole + (int)precision > 10) {
                format = 1;
                printed_exponent = exponent;
                whole = 1;
            }
        }
    }

    if (value.mantissa < 0)
        *out++ = '-';
    int decimal_places = format == 2 ? keep - whole : (int)precision;
    int limit = whole + (decimal_places > 0 ? decimal_places : 0);
    for (int i = whole > 0 ? 0 : whole - 1; i < limit; ++i) {
        if (i == whole && decimal_places > 0)
            *out++ = radix;
        else if (!format && i > 0 && i < whole && (whole - i) % 3 == 0)
            *out++ = radix == '.' ? ',' : '.';
        *out++ = i >= 0 && i < 10 && (format != 2 || i < keep) ? digits[i] : '0';
    }
    if (format == 2 && decimal_places <= 0)
        *out++ = radix;
    if (format) {
        *out++ = 'e';
        *out++ = printed_exponent < 0 ? '-' : '+';
        unsigned absolute = printed_exponent < 0 ? -printed_exponent : printed_exponent;
        if (absolute >= 100)
            *out++ = '0' + absolute / 100;
        *out++ = '0' + absolute / 10 % 10;
        *out++ = '0' + absolute % 10;
    }
    *out = 0;
}

static void display_entry(const FeasibleCalculator *state, char *out)
{
    char radix = state->user_flags & FC_COMMA_RADIX ? ',' : '.';
#ifdef FEASIBILITY_DECIMAL34
    unsigned count = state->entry_digits;
    bool implicit_zero = count == state->fraction;
    unsigned length = count + implicit_zero;
    unsigned width = state->exponent_entry ? 7 : 10;
    unsigned first = length > width ? length - width : 0;
    unsigned radix_at = length - state->fraction;
    if (state->negative)
        *out++ = '-';
    for (unsigned i = first; i < length; ++i) {
        if (state->point && i == radix_at && i != first)
            *out++ = radix;
        unsigned digit = implicit_zero && !i ? 0 : fc_entry_digit(state, i - implicit_zero);
        *out++ = '0' + digit;
    }
    if (state->point && !state->fraction)
        *out++ = radix;
#else
    uint64_t magnitude = state->calc->entry;
    char digits[10];
    unsigned count = 0;
    do {
        digits[count++] = '0' + magnitude % 10;
        magnitude /= 10;
    } while (magnitude && count < sizeof(digits));

    if (state->negative)
        *out++ = '-';
    int whole = (int)count - state->fraction;
    if (whole < 1)
        whole = 1;
    unsigned length = whole + state->fraction;
    unsigned shown = length < sizeof(digits) ? length : sizeof(digits);
    for (unsigned i = 0; i < shown; ++i) {
        if (state->point && i == (unsigned)whole)
            *out++ = radix;
        unsigned index = length - i - 1;
        *out++ = index < count ? digits[index] : '0';
    }
    if (state->point && !state->fraction)
        *out++ = radix;
#endif
    if (state->exponent_entry) {
        *out++ = 'e';
        *out++ = state->exponent_negative ? '-' : '+';
        *out++ = '0' + state->exponent / 10;
        *out++ = '0' + state->exponent % 10;
    }
    *out = 0;
}

static char *write_unsigned(char *out, unsigned value)
{
#ifdef HP15C_BOARD_CE
    if (value >= 1000)
        *out++ = '0' + value / 1000;
    if (value >= 100)
        *out++ = '0' + value / 100 % 10;
#else
    if (value >= 100)
        *out++ = '0' + value / 100;
#endif
    if (value >= 10)
        *out++ = '0' + value / 10 % 10;
    *out++ = '0' + value % 10;
    return out;
}

static void display_memory(const FeasibleCalculator *state, char *out)
{
    unsigned uncommitted = fc_free_bytes(state) / FC_VALUE_BYTES;
    unsigned highest = state->registers - 1;
    unsigned program_slots = (state->program_length + FC_VALUE_BYTES - 1) / FC_VALUE_BYTES;
#ifdef HP15C_BOARD_CE
    char *start = out;
    out = write_unsigned(out, highest);
    *out++ = '.';
    out = write_unsigned(out, uncommitted);
    char *free_end = out;
    *out++ = '.';
    out = write_unsigned(out, program_slots);
    unsigned slots_width = (unsigned)(out - start) - 2; /* Points occupy no position. */
    if (slots_width > 10) {
        *free_end = 0;
        return;
    }
    unsigned remainder = program_slots * FC_VALUE_BYTES - state->program_length;
    unsigned remainder_width = remainder >= 10 ? 2 : 1;
    if (slots_width + remainder_width <= 10) {
        *out++ = slots_width + remainder_width < 10 ? '-' : '.';
        out = write_unsigned(out, remainder);
    }
#else
    out = write_unsigned(out, highest);
    *out++ = ' ';
    out = write_unsigned(out, uncommitted);
    *out++ = ' ';
    out = write_unsigned(out, program_slots);
    *out++ = highest >= 100 && uncommitted >= 100 && program_slots >= 100 ? '.' : '-';
    *out++ = '0' + program_slots * FC_VALUE_BYTES - state->program_length;
#endif
    *out = 0;
}

/* Canonical front-panel key codes for each stored semantic command. */

void fc_display(const FeasibleCalculator *state, char out[FC_DISPLAY_BYTES])
{
    if (state->error) {
        const char *message = "Error 4";
        switch (state->error) {
        case FC_POWER: message = "Pr Error"; break;
        case FC_DOMAIN:
        case FC_DIVIDE_ZERO: message = "Error 0"; break;
        case FC_MATRIX_TEST_ERROR: message = "Error 1"; break;
        case FC_BAD_ADDRESS: message = "Error 3"; break;
        case FC_LABEL_MISSING: message = "Error 4"; break;
        case FC_NO_ROOT: message = "Error 8"; break;
        case FC_NUMERICAL_NESTING: message = "Error 7"; break;
        case FC_RETURN_DEPTH_ERROR: message = "Error 5"; break;
        case FC_BAD_FLAG: message = "Error 6"; break;
        case FC_STATISTICS_ERROR: message = "Error 2"; break;
        case FC_MATRIX_ARGUMENT: message = "Error 11"; break;
#ifdef FEASIBILITY_DECIMAL34
        case FC_WIDE_UNAVAILABLE: message = "Error 12"; break;
#endif
        case FC_STORAGE: message = "Error 10"; break;
        }
        copy_text(out, message);
        return;
    }
    if (state->run.status == FC_RUNNING) {
        copy_text(out, "running");
        return;
    }
    if (state->temporary_view == FC_VIEW_MEMORY) {
        display_memory(state, out);
        return;
    }
#ifdef FEASIBILITY_DECIMAL34
    if (fc_mantissa_view(state->temporary_view)) {
        Decimal34 wide;
        d34_unpack(&wide, &state->snapshot.stack[0]);
        unsigned first = state->temporary_view == FC_VIEW_MANTISSA ? 0 :
                         10 * (state->temporary_view - FC_VIEW_MANTISSA_PINNED);
        for (unsigned i = first; i < first + 10 && i < D34_DIGITS; ++i)
            *out++ = '0' + wide.digit[i];
        *out = 0;
#else
    if (state->temporary_view == FC_VIEW_MANTISSA) {
        mantissa_digits(state->calc->stack[0], out);
        out[10] = 0;
#endif
        return;
    }
    if (state->temporary_view == FC_VIEW_IMAGINARY) {
        display_number(state, state->calc->imaginary[0], out);
        return;
    }
    if (state->editing) {
        fc_display_program(state, state->edit_at, out);
        return;
    }
    Decimal x = state->calc->stack[0];
    if (x.scale == MATRIX_DESCRIPTOR_SCALE && x.mantissa >= 0 && x.mantissa < 5) {
        ArenaMatrix shape = state->matrices[x.mantissa];
        *out++ = 'A' + x.mantissa;
        if (fc_matrix_is_factored(state, x.mantissa)) {
            *out++ = '-';
            *out++ = '-';
        }
        *out++ = ' ';
        out = write_unsigned(out, shape.rows);
        *out++ = ' ';
        out = write_unsigned(out, shape.columns);
        *out = 0;
    } else if (state->calc->entering)
        display_entry(state, out);
    else
        display_number(state, x, out);
}

void FC_ENGINE(board_display)(const void *state, char *out)
{
    fc_display(state, out);
}
