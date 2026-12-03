#include "decimal34.h"
#include "progress.h"
#include "numerics.h"

#include <stdbool.h>

/* Reuse the digit arithmetic with 14 guard digits and a wider scratch range.
 * Only the final result is rounded and checked against the calculator range. */
typedef struct {
    uint8_t digit[48];
    int16_t exponent;
    uint8_t negative;
} GuardDecimal;

enum { GUARD_DIGITS = 48 };
#define GUARD_PRECISION ((D34Precision)GUARD_DIGITS)
#define DECIMAL_EXPONENT_LIMIT 199
#define Decimal34 GuardDecimal
#define D34_DIGITS GUARD_DIGITS
#define DECIMAL_GUARD_ADD
#define d34_add guard_add
#define d34_multiply guard_multiply
#define d34_divide guard_divide
#define d34_sqrt guard_sqrt
#define d34_compare guard_compare
#include "decimal_arithmetic.inc"
#undef Decimal34
#undef D34_DIGITS
#undef DECIMAL_GUARD_ADD
#undef d34_add
#undef d34_multiply
#undef d34_divide
#undef d34_sqrt
#undef d34_compare

static const GuardDecimal one = {.digit = {1}};
static const GuardDecimal minus_one = {.digit = {1}, .negative = 1};
static const GuardDecimal ln10 = {
    .digit = {2,3,0,2,5,8,5,0,9,2,9,9,4,0,4,5,6,8,4,0,1,7,9,9,
              1,4,5,4,6,8,4,3,6,4,2,0,7,6,0,1,1,0,1,4,8,8,6,3}
};

static GuardDecimal widen(const Decimal34 *value)
{
    GuardDecimal result = {.exponent = value->exponent, .negative = value->negative};
    for (unsigned i = 0; i < D34_DIGITS; ++i)
        result.digit[i] = value->digit[i];
    return result;
}

static unsigned narrow(Decimal34 *out, const GuardDecimal *value)
{
    *out = (Decimal34){0};
    if (!value->digit[0])
        return D34_OK;
    int exponent = value->exponent;
    for (unsigned i = 0; i < D34_DIGITS; ++i)
        out->digit[i] = value->digit[i];
    if (value->digit[D34_DIGITS] >= 5) {
        unsigned i = D34_DIGITS;
        while (i && out->digit[i - 1] == 9)
            out->digit[--i] = 0;
        if (i)
            ++out->digit[i - 1];
        else {
            out->digit[0] = 1;
            ++exponent;
        }
    }
    if (exponent < -99) {
        *out = (Decimal34){0};
        return D34_OK;
    }
    out->negative = value->negative;
    if (exponent > 99) {
        for (unsigned i = 0; i < D34_DIGITS; ++i)
            out->digit[i] = 9;
        out->exponent = 99;
        return D34_OVERFLOW;
    }
    out->exponent = exponent;
    return D34_OK;
}

static GuardDecimal integer(int value)
{
    GuardDecimal out = {.negative = value < 0};
    unsigned n = value < 0 ? -value : value;
    unsigned digits = n >= 100 ? 3 : n >= 10 ? 2 : 1;
    out.exponent = digits - 1;
    while (digits) {
        out.digit[--digits] = n % 10;
        n /= 10;
    }
    return out;
}

static void divide_small(GuardDecimal *value, unsigned divisor)
{
    /* Decimal long division with one extra digit for rounding. */
    unsigned remainder = 0, written = 0;
    int exponent = value->exponent;
    for (unsigned i = 0; written <= GUARD_DIGITS; ++i) {
        unsigned numerator = remainder * 10 + (i < GUARD_DIGITS ? value->digit[i] : 0);
        unsigned digit = numerator / divisor;
        remainder = numerator - digit * divisor;
        if (!digit && !written) {
            if (!remainder) {
                *value = (GuardDecimal){0};
                return;
            }
            --exponent;
        } else if (written < GUARD_DIGITS) {
            value->digit[written++] = digit;
        } else {
            if (digit >= 5) {
                while (written && value->digit[written - 1] == 9)
                    value->digit[--written] = 0;
                if (written)
                    ++value->digit[written - 1];
                else {
                    value->digit[0] = 1;
                    ++exponent;
                }
            }
            break;
        }
    }
    value->exponent = exponent;
}

static void exponential_guarded(GuardDecimal *out, GuardDecimal argument)
{
    const GuardDecimal bound = {.digit = {2,4}, .exponent = 2};
    const GuardDecimal small = {.digit = {6,2,5}, .exponent = -2};
    bool negative = argument.negative;
    argument.negative = false;
    if (guard_compare(&argument, &bound) > 0) {
        *out = negative ? (GuardDecimal){0}
                        : (GuardDecimal){.digit = {1}, .exponent = 101};
        return;
    }

    unsigned squares = 0;
    while (guard_compare(&argument, &small) > 0) {
        FC_PROGRESS();
        divide_small(&argument, 2);
        ++squares;
    }
    argument.negative = negative && argument.digit[0];
    GuardDecimal sum = one, term = one;
    for (unsigned n = 1; argument.digit[0]; ++n) {
        FC_PROGRESS();
        guard_multiply(&term, &term, &argument, GUARD_PRECISION);
        divide_small(&term, n);
        if (!term.digit[0] || term.exponent < -GUARD_DIGITS - 1)
            break;
        guard_add(&sum, &sum, &term, GUARD_PRECISION);
    }
    while (squares--)
        guard_multiply(&sum, &sum, &sum, GUARD_PRECISION);
    *out = sum;
}

static unsigned exponential(Decimal34 *out, GuardDecimal argument)
{
    GuardDecimal result;
    exponential_guarded(&result, argument);
    return narrow(out, &result);
}

unsigned d34_exp(Decimal34 *out, const Decimal34 *value)
{
    return exponential(out, widen(value));
}

unsigned d34_exp10(Decimal34 *out, const Decimal34 *value)
{
    GuardDecimal argument = widen(value);
    if (argument.digit[0] && argument.exponent >= 0 && argument.exponent <= 2) {
        unsigned n = 0;
        bool integral = true;
        for (int i = 0; i < D34_DIGITS; ++i)
            if (i <= argument.exponent)
                n = 10 * n + argument.digit[i];
            else if (argument.digit[i])
                integral = false;
        if (integral) {
            GuardDecimal power = one;
            power.exponent = argument.negative ? -(int)n : (int)n;
            return narrow(out, &power);
        }
    }
    guard_multiply(&argument, &argument, &ln10, GUARD_PRECISION);
    return exponential(out, argument);
}

static GuardDecimal atanh_series(GuardDecimal ratio)
{
    GuardDecimal square, term = ratio;
    guard_multiply(&square, &ratio, &ratio, GUARD_PRECISION);
    GuardDecimal sum = ratio;
    for (unsigned n = 3; ratio.digit[0]; n += 2) {
        FC_PROGRESS();
        guard_multiply(&term, &term, &square, GUARD_PRECISION);
        GuardDecimal next = term;
        divide_small(&next, n);
        if (!next.digit[0] || next.exponent < sum.exponent - GUARD_DIGITS - 1)
            break;
        guard_add(&sum, &sum, &next, GUARD_PRECISION);
    }
    return sum;
}

static void logarithm(GuardDecimal *out, GuardDecimal argument, bool common)
{
    const GuardDecimal lower = {.digit = {9}, .exponent = -1};
    const GuardDecimal upper = {.digit = {1,1}};
    int decade = 0;
    unsigned roots = 0;
    if (guard_compare(&argument, &lower) < 0 || guard_compare(&argument, &upper) > 0) {
        decade = argument.exponent;
        argument.exponent = 0;
        while (guard_compare(&argument, &upper) > 0) {
            guard_sqrt(&argument, &argument, GUARD_PRECISION);
            ++roots;
        }
    }
    GuardDecimal difference, sum, ratio;
    guard_add(&difference, &argument, &minus_one, GUARD_PRECISION);
    guard_add(&sum, &argument, &one, GUARD_PRECISION);
    guard_divide(&ratio, &difference, &sum, GUARD_PRECISION);
    sum = atanh_series(ratio);
    GuardDecimal factor = integer(2u << roots);
    guard_multiply(&sum, &sum, &factor, GUARD_PRECISION);
    if (common)
        guard_divide(&sum, &sum, &ln10, GUARD_PRECISION);
    GuardDecimal offset = integer(decade);
    if (!common)
        guard_multiply(&offset, &offset, &ln10, GUARD_PRECISION);
    guard_add(out, &sum, &offset, GUARD_PRECISION);
}

static unsigned log_result(Decimal34 *out, const Decimal34 *value, bool common)
{
    if (value->negative || !value->digit[0])
        return D34_DOMAIN;
    GuardDecimal result;
    logarithm(&result, widen(value), common);
    return narrow(out, &result);
}

unsigned d34_ln(Decimal34 *out, const Decimal34 *value)
{
    return log_result(out, value, false);
}

unsigned d34_log10(Decimal34 *out, const Decimal34 *value)
{
    return log_result(out, value, true);
}

static int integer_parity(const Decimal34 *value)
{
    if (value->exponent < 0)
        return -1;
    if (value->exponent >= D34_DIGITS)
        return 0;
    for (int i = value->exponent + 1; i < D34_DIGITS; ++i)
        if (value->digit[i])
            return -1;
    return value->digit[value->exponent] & 1;
}

static unsigned integer_power(Decimal34 *out, GuardDecimal base, const Decimal34 *exponent)
{
    unsigned count = 0;
    for (int i = 0; i <= exponent->exponent; ++i)
        count = count * 10 + exponent->digit[i];
    if (exponent->negative)
        guard_divide(&base, &one, &base, GUARD_PRECISION);
    GuardDecimal result = one;
    while (count) {
        FC_PROGRESS();
        if (count & 1)
            guard_multiply(&result, &result, &base, GUARD_PRECISION);
        count >>= 1;
        if (count)
            guard_multiply(&base, &base, &base, GUARD_PRECISION);
    }
    return narrow(out, &result);
}

unsigned d34_power(Decimal34 *out, const Decimal34 *base, const Decimal34 *exponent)
{
    if (!base->digit[0]) {
        if (!exponent->digit[0] || exponent->negative)
            return D34_DOMAIN;
        *out = (Decimal34){0};
        return D34_OK;
    }
    if (!exponent->digit[0])
        return narrow(out, &one);
    int parity = integer_parity(exponent);
    if (base->negative && parity < 0)
        return D34_DOMAIN;

    bool negative = base->negative;
    GuardDecimal magnitude = widen(base);
    magnitude.negative = false;
    GuardDecimal power = widen(exponent);
    const GuardDecimal half = {.digit = {5}, .exponent = -1};
    unsigned status;
    if (parity >= 0 && exponent->exponent <= 2) {
        status = integer_power(out, magnitude, exponent);
    } else if (guard_compare(&power, &half) == 0) {
        return d34_sqrt(out, base, D34_EXTENDED);
    } else {
        GuardDecimal argument;
        logarithm(&argument, magnitude, false);
        guard_multiply(&argument, &argument, &power, GUARD_PRECISION);
        status = exponential(out, argument);
    }
    if (out->digit[0])
        out->negative = negative && parity == 1;
    return status;
}

/* Fixed-point reduction keeps 150 fractional places before using the
 * 48-digit arithmetic. Every stored input fits this fixed-point scale. */
enum { ANGLE_SCALE = 150, ANGLE_DIGITS = ANGLE_SCALE + 4 };
enum { ANGLE_RADIANS = 0, ANGLE_HALF_TURNS = 2, ANGLE_LOG10_RADIANS = 10 };
static const uint8_t radian_quadrant[ANGLE_DIGITS] = {
    4, 6, 0, 4, 0, 7, 9, 7, 6, 2, 6, 8, 5, 1, 1, 1,
    9, 2, 5, 7, 7, 4, 0, 3, 2, 2, 9, 6, 4, 5, 3, 2,
    3, 3, 5, 1, 1, 4, 6, 6, 5, 2, 3, 4, 0, 4, 7, 0,
    1, 9, 9, 3, 3, 5, 8, 5, 0, 1, 7, 6, 2, 1, 4, 7,
    1, 0, 4, 1, 3, 9, 9, 4, 4, 0, 1, 3, 4, 1, 3, 0,
    2, 8, 0, 9, 3, 5, 1, 6, 9, 2, 2, 7, 4, 7, 8, 4,
    0, 1, 9, 2, 5, 5, 7, 8, 6, 9, 9, 6, 4, 8, 5, 8,
    9, 0, 2, 4, 4, 1, 5, 7, 9, 3, 6, 1, 9, 6, 1, 2,
    3, 1, 3, 2, 9, 1, 6, 6, 9, 8, 4, 9, 7, 6, 2, 3,
    6, 9, 7, 0, 7, 5, 1,
};

/* pi / (2 ln(10)), in the same fixed-point format. */
static const uint8_t common_exp_quadrant[ANGLE_DIGITS] = {
    2, 6, 4, 9, 4, 5, 2, 8, 4, 2, 3, 4, 7, 3, 6, 2,
    3, 9, 6, 6, 0, 0, 5, 0, 4, 1, 3, 9, 1, 0, 2, 9,
    9, 8, 6, 1, 6, 2, 7, 7, 1, 9, 6, 2, 2, 3, 0, 8,
    0, 7, 6, 3, 6, 3, 8, 3, 2, 0, 3, 0, 1, 7, 4, 7,
    6, 4, 3, 3, 6, 2, 8, 0, 1, 3, 1, 0, 8, 6, 8, 0,
    4, 1, 6, 9, 7, 9, 9, 5, 6, 3, 7, 2, 4, 0, 5, 9,
    9, 9, 6, 2, 6, 9, 1, 6, 8, 1, 4, 7, 3, 6, 0, 5,
    0, 1, 5, 8, 8, 7, 7, 6, 5, 1, 7, 2, 1, 8, 1, 9,
    8, 2, 4, 7, 3, 7, 6, 0, 2, 9, 0, 2, 9, 6, 7, 1,
    8, 8, 1, 2, 8, 6,
};

static void scale_angle(GuardDecimal *value, const GuardDecimal *half_pi,
                        unsigned units, bool to_radians)
{
    if (to_radians) {
        guard_multiply(value, value, half_pi, GUARD_PRECISION);
        divide_small(value, units);
    } else {
        GuardDecimal factor = integer(units);
        guard_multiply(value, value, &factor, GUARD_PRECISION);
        guard_divide(value, value, half_pi, GUARD_PRECISION);
    }
}

static unsigned reduce_angle(GuardDecimal *out, const GuardDecimal *value, unsigned units, bool *exact_half)
{
    unsigned quadrant = 0;
    bool fractional_quadrant = units == ANGLE_LOG10_RADIANS || units == ANGLE_HALF_TURNS;
    if (!value->digit[0] || value->exponent < (fractional_quadrant ? -1 : 0)) {
        *out = *value;
        out->negative = false;
    } else {
        uint8_t decimal_quadrant[ANGLE_DIGITS] = {0};
        const uint8_t *divisor = units == ANGLE_LOG10_RADIANS ? common_exp_quadrant : radian_quadrant;
        if (units == ANGLE_HALF_TURNS) {
            decimal_quadrant[ANGLE_SCALE - 1] = 5;
            divisor = decimal_quadrant;
        }
        if (units == 90 || units == 100) {
            decimal_quadrant[ANGLE_SCALE + 1] = units == 90 ? 9 : 0;
            decimal_quadrant[ANGLE_SCALE + 2] = units == 100;
            divisor = decimal_quadrant;
        }
        uint8_t remainder[ANGLE_DIGITS] = {0};
        for (int position = value->exponent; position >= -ANGLE_SCALE; --position) {
            FC_PROGRESS();
            unsigned input = value->exponent - position;
            for (unsigned i = ANGLE_DIGITS - 1; i; --i)
                remainder[i] = remainder[i - 1];
            remainder[0] = input < GUARD_DIGITS ? value->digit[input] : 0;
            quadrant *= 10;
            while (compare(remainder, divisor, ANGLE_DIGITS) >= 0) {
                subtract(remainder, divisor, ANGLE_DIGITS);
                ++quadrant;
            }
            quadrant &= 3;
        }
        for (unsigned i = 0; i < ANGLE_DIGITS; ++i)
            decimal_quadrant[i] = divisor[i];
        subtract(decimal_quadrant, remainder, ANGLE_DIGITS);
        bool reflect = compare(remainder, decimal_quadrant, ANGLE_DIGITS) > 0;
        finish(out, reflect ? decimal_quadrant : remainder, ANGLE_DIGITS,
               -ANGLE_SCALE, reflect, GUARD_PRECISION);
        quadrant = (quadrant + reflect) & 3;
    }
    *exact_half = false;
    if (units == 90 && out->exponent == 1) {
        GuardDecimal magnitude = *out;
        magnitude.negative = false;
        const GuardDecimal thirty = {.digit = {3}, .exponent = 1};
        *exact_half = guard_compare(&magnitude, &thirty) == 0;
    }
    if (units == ANGLE_LOG10_RADIANS) {
        guard_multiply(out, out, &ln10, GUARD_PRECISION);
    } else if (units) {
        GuardDecimal half_pi;
        finish(&half_pi, radian_quadrant, ANGLE_DIGITS, -ANGLE_SCALE, false, GUARD_PRECISION);
        if (units == ANGLE_HALF_TURNS) {
            guard_multiply(out, out, &half_pi, GUARD_PRECISION);
            guard_add(out, out, out, GUARD_PRECISION);
        } else {
            scale_angle(out, &half_pi, units, true);
        }
    }
    return quadrant;
}

static void negate_nonzero(GuardDecimal *value)
{
    if (value->digit[0])
        value->negative ^= 1;
}

static void paired_series(GuardDecimal *sine, GuardDecimal *cosine,
                          const GuardDecimal *angle, bool alternating)
{
    GuardDecimal square, sine_term = *angle, cosine_term = one;
    *sine = sine_term;
    *cosine = cosine_term;
    guard_multiply(&square, angle, angle, GUARD_PRECISION);
    if (alternating)
        negate_nonzero(&square);
    for (unsigned n = 2; square.digit[0]; n += 2) {
        FC_PROGRESS();
        guard_multiply(&sine_term, &sine_term, &square, GUARD_PRECISION);
        divide_small(&sine_term, n * (n + 1));
        guard_multiply(&cosine_term, &cosine_term, &square, GUARD_PRECISION);
        divide_small(&cosine_term, n * (n - 1));
        if ((!sine_term.digit[0] || sine_term.exponent < sine->exponent - GUARD_DIGITS - 1) &&
            (!cosine_term.digit[0] || cosine_term.exponent < -GUARD_DIGITS - 1))
            break;
        guard_add(sine, sine, &sine_term, GUARD_PRECISION);
        guard_add(cosine, cosine, &cosine_term, GUARD_PRECISION);
    }
}

static void guarded_circular(GuardDecimal *sin_result, GuardDecimal *cos_result,
                             const GuardDecimal *value, unsigned quadrant_units)
{
    GuardDecimal angle;
    bool exact_half;
    unsigned quadrant = reduce_angle(&angle, value, quadrant_units, &exact_half);
    GuardDecimal *sine = quadrant & 1 ? cos_result : sin_result;
    GuardDecimal *cosine = quadrant & 1 ? sin_result : cos_result;
    paired_series(sine, cosine, &angle, true);
    if (exact_half)
        *sine = (GuardDecimal){.digit = {5}, .exponent = -1, .negative = angle.negative};
    if (((quadrant & 2) != 0) != value->negative)
        negate_nonzero(sin_result);
    if (((quadrant + 1) & 2) != 0)
        negate_nonzero(cos_result);
}

static void circular_components(GuardDecimal *sin_result, GuardDecimal *cos_result,
                                const Decimal34 *value, unsigned quadrant_units)
{
    GuardDecimal angle = widen(value);
    guarded_circular(sin_result, cos_result, &angle, quadrant_units);
}

unsigned d34_circular(Decimal34 *out, const Decimal34 *value,
                      D34Circular operation, unsigned quadrant_units)
{
    GuardDecimal angle, sine, cosine;
    circular_components(&sine, &cosine, value, quadrant_units);
    GuardDecimal *sin_result = &sine, *cos_result = &cosine;
    if (operation == D34_SIN)
        return narrow(out, sin_result);
    if (operation == D34_COS)
        return narrow(out, cos_result);
    if (!cos_result->digit[0]) {
        GuardDecimal limit = {.digit = {1}, .exponent = 100};
        return narrow(out, &limit);
    }
    guard_divide(&angle, sin_result, cos_result, GUARD_PRECISION);
    return narrow(out, &angle);
}

static void arctangent(GuardDecimal *result, GuardDecimal argument, const GuardDecimal *half_pi)
{
    bool reciprocal = guard_compare(&argument, &one) > 0;
    if (reciprocal)
        guard_divide(&argument, &one, &argument, GUARD_PRECISION);
    const GuardDecimal small = {.digit = {1, 2, 5}, .exponent = -1};
    unsigned scale = 1;
    while (guard_compare(&argument, &small) > 0) {
        FC_PROGRESS();
        /* tan(a/2) = tan(a) / (1 + sqrt(1 + tan(a)^2)). */
        GuardDecimal divisor;
        guard_multiply(&divisor, &argument, &argument, GUARD_PRECISION);
        guard_add(&divisor, &divisor, &one, GUARD_PRECISION);
        guard_sqrt(&divisor, &divisor, GUARD_PRECISION);
        guard_add(&divisor, &divisor, &one, GUARD_PRECISION);
        guard_divide(&argument, &argument, &divisor, GUARD_PRECISION);
        scale *= 2;
    }

    GuardDecimal square, sum = argument, term = argument;
    guard_multiply(&square, &argument, &argument, GUARD_PRECISION);
    negate_nonzero(&square);
    for (unsigned n = 3; square.digit[0]; n += 2) {
        FC_PROGRESS();
        guard_multiply(&term, &term, &square, GUARD_PRECISION);
        GuardDecimal next = term;
        divide_small(&next, n);
        if (!next.digit[0] || next.exponent < sum.exponent - GUARD_DIGITS - 1)
            break;
        guard_add(&sum, &sum, &next, GUARD_PRECISION);
    }
    GuardDecimal factor = integer(scale);
    guard_multiply(result, &sum, &factor, GUARD_PRECISION);
    if (reciprocal) {
        negate_nonzero(result);
        guard_add(result, half_pi, result, GUARD_PRECISION);
    }
}

unsigned d34_inverse_circular(Decimal34 *out, const Decimal34 *value,
                              D34Circular operation, unsigned quadrant_units)
{
    GuardDecimal magnitude = widen(value);
    magnitude.negative = false;
    int relative_to_one = guard_compare(&magnitude, &one);
    if (operation != D34_TAN && relative_to_one > 0)
        return D34_DOMAIN;

    GuardDecimal half_pi, result;
    finish(&half_pi, radian_quadrant, ANGLE_DIGITS, -ANGLE_SCALE, false, GUARD_PRECISION);
    if (operation == D34_TAN) {
        arctangent(&result, magnitude, &half_pi);
    } else if (relative_to_one == 0 || !magnitude.digit[0]) {
        bool right_angle = (relative_to_one == 0) == (operation == D34_SIN);
        result = right_angle ? half_pi : (GuardDecimal){0};
    } else {
        /* The factored form preserves the small distance from either endpoint. */
        GuardDecimal height, sum;
        guard_add(&sum, &one, &magnitude, GUARD_PRECISION);
        negate_nonzero(&magnitude);
        guard_add(&height, &one, &magnitude, GUARD_PRECISION);
        negate_nonzero(&magnitude);
        guard_multiply(&height, &height, &sum, GUARD_PRECISION);
        guard_sqrt(&height, &height, GUARD_PRECISION);
        if (operation == D34_SIN)
            guard_divide(&result, &magnitude, &height, GUARD_PRECISION);
        else
            guard_divide(&result, &height, &magnitude, GUARD_PRECISION);
        arctangent(&result, result, &half_pi);
    }

    if (value->negative) {
        negate_nonzero(&result);
        if (operation == D34_COS) {
            guard_add(&result, &half_pi, &result, GUARD_PRECISION);
            guard_add(&result, &half_pi, &result, GUARD_PRECISION);
        }
    }
    if (quadrant_units)
        scale_angle(&result, &half_pi, quadrant_units, false);
    return narrow(out, &result);
}

unsigned d34_coordinates(Decimal34 *x_out, Decimal34 *y_out, const Decimal34 *x,
                         const Decimal34 *y, unsigned quadrant_units, bool rectangular)
{
    GuardDecimal real = widen(x), other;
    if (rectangular) {
        GuardDecimal cosine;
        circular_components(&other, &cosine, y, quadrant_units);
        guard_multiply(&other, &other, &real, GUARD_PRECISION);
        guard_multiply(&real, &real, &cosine, GUARD_PRECISION);
    } else {
        GuardDecimal ordinate = widen(y), half_pi, square, total;
        real.negative = false;
        ordinate.negative = false;
        finish(&half_pi, radian_quadrant, ANGLE_DIGITS, -ANGLE_SCALE, false, GUARD_PRECISION);
        if (real.digit[0]) {
            guard_divide(&other, &ordinate, &real, GUARD_PRECISION);
            arctangent(&other, other, &half_pi);
        } else {
            other = ordinate.digit[0] ? half_pi : (GuardDecimal){0};
        }
        if (x->negative) {
            negate_nonzero(&other);
            guard_add(&other, &half_pi, &other, GUARD_PRECISION);
            guard_add(&other, &half_pi, &other, GUARD_PRECISION);
        }
        if (y->negative)
            negate_nonzero(&other);
        if (quadrant_units)
            scale_angle(&other, &half_pi, quadrant_units, false);
        guard_multiply(&square, &real, &real, GUARD_PRECISION);
        guard_multiply(&total, &ordinate, &ordinate, GUARD_PRECISION);
        guard_add(&total, &total, &square, GUARD_PRECISION);
        guard_sqrt(&real, &total, GUARD_PRECISION);
    }
    unsigned status = narrow(x_out, &real);
    return status | narrow(y_out, &other);
}

unsigned d34_convert_angle(Decimal34 *out, const Decimal34 *value, bool to_radians)
{
    GuardDecimal half_pi, result = widen(value);
    finish(&half_pi, radian_quadrant, ANGLE_DIGITS, -ANGLE_SCALE, false, GUARD_PRECISION);
    scale_angle(&result, &half_pi, 90, to_radians);
    return narrow(out, &result);
}

unsigned d34_hyperbolic(Decimal34 *out, const Decimal34 *value, D34Circular operation)
{
    GuardDecimal argument = widen(value), sine, cosine, result;
    argument.negative = false;
    if (guard_compare(&argument, &one) <= 0) {
        paired_series(&sine, &cosine, &argument, false);
        if (operation == D34_TAN)
            guard_divide(&result, &sine, &cosine, GUARD_PRECISION);
        else
            result = operation == D34_SIN ? sine : cosine;
    } else {
        GuardDecimal growth, decay;
        exponential_guarded(&growth, argument);
        guard_divide(&decay, &one, &growth, GUARD_PRECISION);
        if (operation != D34_SIN)
            guard_add(&cosine, &growth, &decay, GUARD_PRECISION);
        if (operation != D34_COS) {
            negate_nonzero(&decay);
            guard_add(&sine, &growth, &decay, GUARD_PRECISION);
        }
        if (operation == D34_TAN)
            guard_divide(&result, &sine, &cosine, GUARD_PRECISION);
        else {
            result = operation == D34_SIN ? sine : cosine;
            divide_small(&result, 2);
        }
    }
    if (value->negative && operation != D34_COS)
        negate_nonzero(&result);
    return narrow(out, &result);
}

static void logarithm_one_plus(GuardDecimal *out, GuardDecimal increment)
{
    const GuardDecimal small = {.digit = {1}, .exponent = -1};
    if (guard_compare(&increment, &small) > 0) {
        guard_add(&increment, &one, &increment, GUARD_PRECISION);
        logarithm(out, increment, false);
    } else {
        const GuardDecimal two = {.digit = {2}};
        GuardDecimal ratio;
        guard_add(&ratio, &two, &increment, GUARD_PRECISION);
        guard_divide(&ratio, &increment, &ratio, GUARD_PRECISION);
        *out = atanh_series(ratio);
        guard_add(out, out, out, GUARD_PRECISION);
    }
}

unsigned d34_inverse_hyperbolic(Decimal34 *out, const Decimal34 *value, D34Circular operation)
{
    GuardDecimal x = widen(value), increment, result;
    x.negative = false;
    int relative_to_one = guard_compare(&x, &one);
    if ((operation == D34_COS && (value->negative || relative_to_one < 0)) ||
        (operation == D34_TAN && relative_to_one > 0))
        return D34_DOMAIN;
    if (operation == D34_TAN && relative_to_one == 0) {
        GuardDecimal limit = {.digit = {1}, .exponent = 100, .negative = value->negative};
        return narrow(out, &limit);
    }

    if (operation == D34_SIN) {
        /* asinh(x) = log1p(x + x² / (1 + sqrt(1 + x²))). */
        GuardDecimal square, root;
        guard_multiply(&square, &x, &x, GUARD_PRECISION);
        guard_add(&root, &one, &square, GUARD_PRECISION);
        guard_sqrt(&root, &root, GUARD_PRECISION);
        guard_add(&root, &one, &root, GUARD_PRECISION);
        guard_divide(&increment, &square, &root, GUARD_PRECISION);
        guard_add(&increment, &x, &increment, GUARD_PRECISION);
    } else if (operation == D34_COS) {
        /* acosh(x) = log1p((x - 1) + sqrt((x - 1)(x + 1))). */
        GuardDecimal distance, root;
        guard_add(&distance, &x, &minus_one, GUARD_PRECISION);
        guard_add(&root, &x, &one, GUARD_PRECISION);
        guard_multiply(&root, &root, &distance, GUARD_PRECISION);
        guard_sqrt(&root, &root, GUARD_PRECISION);
        guard_add(&increment, &distance, &root, GUARD_PRECISION);
    } else {
        /* atanh(x) = log1p(2x / (1 - x)) / 2. */
        GuardDecimal distance;
        negate_nonzero(&x);
        guard_add(&distance, &one, &x, GUARD_PRECISION);
        negate_nonzero(&x);
        guard_add(&increment, &x, &x, GUARD_PRECISION);
        guard_divide(&increment, &increment, &distance, GUARD_PRECISION);
    }
    logarithm_one_plus(&result, increment);
    if (operation == D34_TAN)
        divide_small(&result, 2);
    if (value->negative)
        negate_nonzero(&result);
    return narrow(out, &result);
}

/* Stirling coefficients B_(2k) / (2k(2k-1)) for k = 1 through 19.
 * At z >= 40, the first omitted term has magnitude below 4.1e-50. */
static const GuardDecimal stirling_coefficients[] = {
    {.digit = {8,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3}, .exponent = -2},
    {.digit = {2,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,8}, .exponent = -3, .negative = 1},
    {.digit = {7,9,3,6,5,0,7,9,3,6,5,0,7,9,3,6,5,0,7,9,3,6,5,0,7,9,3,6,5,0,7,9,3,6,5,0,7,9,3,6,5,0,7,9,3,6,5,1}, .exponent = -4},
    {.digit = {5,9,5,2,3,8,0,9,5,2,3,8,0,9,5,2,3,8,0,9,5,2,3,8,0,9,5,2,3,8,0,9,5,2,3,8,0,9,5,2,3,8,0,9,5,2,3,8}, .exponent = -4, .negative = 1},
    {.digit = {8,4,1,7,5,0,8,4,1,7,5,0,8,4,1,7,5,0,8,4,1,7,5,0,8,4,1,7,5,0,8,4,1,7,5,0,8,4,1,7,5,0,8,4,1,7,5,1}, .exponent = -4},
    {.digit = {1,9,1,7,5,2,6,9,1,7,5,2,6,9,1,7,5,2,6,9,1,7,5,2,6,9,1,7,5,2,6,9,1,7,5,2,6,9,1,7,5,2,6,9,1,7,5,3}, .exponent = -3, .negative = 1},
    {.digit = {6,4,1,0,2,5,6,4,1,0,2,5,6,4,1,0,2,5,6,4,1,0,2,5,6,4,1,0,2,5,6,4,1,0,2,5,6,4,1,0,2,5,6,4,1,0,2,6}, .exponent = -3},
    {.digit = {2,9,5,5,0,6,5,3,5,9,4,7,7,1,2,4,1,8,3,0,0,6,5,3,5,9,4,7,7,1,2,4,1,8,3,0,0,6,5,3,5,9,4,7,7,1,2,4}, .exponent = -2, .negative = 1},
    {.digit = {1,7,9,6,4,4,3,7,2,3,6,8,8,3,0,5,7,3,1,6,4,9,3,8,4,9,0,0,1,5,8,8,9,3,9,6,6,9,4,3,5,0,2,5,4,7,2,2}, .exponent = -1},
    {.digit = {1,3,9,2,4,3,2,2,1,6,9,0,5,9,0,1,1,1,6,4,2,7,4,3,2,2,1,6,9,0,5,9,0,1,1,1,6,4,2,7,4,3,2,2,1,6,9,1}, .exponent = 0, .negative = 1},
    {.digit = {1,3,4,0,2,8,6,4,0,4,4,1,6,8,3,9,1,9,9,4,4,7,8,9,5,1,0,0,0,6,9,0,1,3,1,1,2,4,9,1,3,7,3,3,6,0,9,4}, .exponent = 1},
    {.digit = {1,5,6,8,4,8,2,8,4,6,2,6,0,0,2,0,1,7,3,0,6,3,6,5,1,3,2,4,5,2,0,8,8,9,7,3,8,2,8,1,0,4,2,6,2,8,8,7}, .exponent = 2, .negative = 1},
    {.digit = {2,1,9,3,1,0,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3}, .exponent = 3},
    {.digit = {3,6,1,0,8,7,7,1,2,5,3,7,2,4,9,8,9,3,5,7,1,7,3,2,6,5,2,1,9,2,4,2,2,3,0,7,3,6,4,8,3,6,1,0,0,4,6,8}, .exponent = 4, .negative = 1},
    {.digit = {6,9,1,4,7,2,2,6,8,8,5,1,3,1,3,0,6,7,1,0,8,3,9,5,2,5,0,7,7,5,6,7,3,4,6,7,5,5,3,3,3,4,0,7,1,6,8,8}, .exponent = 5},
    {.digit = {1,5,2,3,8,2,2,1,5,3,9,4,0,7,4,1,6,1,9,2,2,8,3,3,6,4,9,5,8,8,8,6,7,8,0,5,1,8,6,5,9,0,7,6,5,3,3,8}, .exponent = 7, .negative = 1},
    {.digit = {3,8,2,9,0,0,7,5,1,3,9,1,4,1,4,1,4,1,4,1,4,1,4,1,4,1,4,1,4,1,4,1,4,1,4,1,4,1,4,1,4,1,4,1,4,1,4,1}, .exponent = 8},
    {.digit = {1,0,8,8,2,2,6,6,0,3,5,7,8,4,3,9,1,0,8,9,0,1,5,1,4,9,1,6,5,5,2,5,1,0,5,3,7,4,7,2,9,4,3,4,8,7,9,8}, .exponent = 10, .negative = 1},
    {.digit = {3,4,7,3,2,0,2,8,3,7,6,5,0,0,2,2,5,2,2,5,2,2,5,2,2,5,2,2,5,2,2,5,2,2,5,2,2,5,2,2,5,2,2,5,2,2,5,2}, .exponent = 11},
};
static const GuardDecimal log_sqrt_two_pi = {.digit = {9,1,8,9,3,8,5,3,3,2,0,4,6,7,2,7,4,1,7,8,0,3,2,9,7,3,6,4,0,5,6,1,7,6,3,9,8,6,1,3,9,7,4,7,3,6,3,8}, .exponent = -1};

static void log_gamma(GuardDecimal *out, const GuardDecimal *z)
{
    GuardDecimal inverse, square, correction = {0};
    guard_divide(&inverse, &one, z, GUARD_PRECISION);
    guard_multiply(&square, &inverse, &inverse, GUARD_PRECISION);
    for (unsigned i = sizeof(stirling_coefficients) / sizeof(stirling_coefficients[0]); i--;) {
        FC_PROGRESS();
        guard_multiply(&correction, &correction, &square, GUARD_PRECISION);
        guard_add(&correction, &correction, &stirling_coefficients[i], GUARD_PRECISION);
    }
    guard_multiply(&correction, &correction, &inverse, GUARD_PRECISION);

    const GuardDecimal minus_half = {.digit = {5}, .exponent = -1, .negative = 1};
    GuardDecimal factor, log_z, negative_z = *z;
    negative_z.negative = true;
    logarithm(&log_z, *z, false);
    guard_add(&factor, z, &minus_half, GUARD_PRECISION);
    guard_multiply(out, &factor, &log_z, GUARD_PRECISION);
    guard_add(out, out, &negative_z, GUARD_PRECISION);
    guard_add(out, out, &log_sqrt_two_pi, GUARD_PRECISION);
    guard_add(out, out, &correction, GUARD_PRECISION);
}

unsigned d34_factorial(Decimal34 *out, const Decimal34 *input)
{
    GuardDecimal value = widen(input);
    const GuardDecimal positive_limit = {.digit = {7}, .exponent = 1};
    bool integral = integer_parity(input) >= 0;
    if ((input->negative && integral) || guard_compare(&value, &positive_limit) >= 0) {
        GuardDecimal limit = {.digit = {1}, .exponent = 100, .negative = input->negative};
        return narrow(out, &limit);
    }
    if (integral)
        return d34_counting(out, input, input, false);

    const GuardDecimal negative_limit = {.digit = {1,2}, .exponent = 2, .negative = 1};
    if (guard_compare(&value, &negative_limit) < 0) {
        *out = (Decimal34){0};
        return D34_OK;
    }

    /* Shift z = x + 1 to the Stirling range and retain the recurrence
     * product's exponent separately to cover both ends of the output range. */
    const GuardDecimal target = {.digit = {4}, .exponent = 1};
    GuardDecimal z, product = one, result;
    int product_exponent = 0;
    guard_add(&z, &value, &one, GUARD_PRECISION);
    while (guard_compare(&z, &target) < 0) {
        FC_PROGRESS();
        guard_multiply(&product, &z, &product, GUARD_PRECISION);
        product_exponent += product.exponent;
        product.exponent = 0;
        guard_add(&z, &z, &one, GUARD_PRECISION);
    }
    log_gamma(&result, &z);
    exponential_guarded(&result, result);
    guard_divide(&result, &result, &product, GUARD_PRECISION);
    result.exponent -= product_exponent;
    return narrow(out, &result);
}

unsigned d34_sqrt_dot_read(Decimal34 *out, D34ReadPair read, const void *context, unsigned count)
{
    uint8_t digits[D34_DOT_DIGITS];
    GuardDecimal sum;
    bool negative = d34_dot_digits(digits, read, context, count);
    unsigned status = finish(&sum, digits, sizeof(digits), D34_DOT_LOWEST,
                             negative, GUARD_PRECISION);
    if (status == D34_OVERFLOW) {
        const GuardDecimal limit = {.digit = {1}, .exponent = 100};
        return narrow(out, &limit);
    }
    status = guard_sqrt(&sum, &sum, GUARD_PRECISION);
    return status == D34_DOMAIN ? status : narrow(out, &sum);
}

typedef struct {
    const Decimal34 *n, *sum, *a, *b;
} StatisticsMoment;

static void read_moment(const void *context, unsigned i, Decimal34 *left, Decimal34 *right)
{
    const StatisticsMoment *moment = context;
    *left = i ? *moment->a : *moment->n;
    *right = i ? *moment->b : *moment->sum;
    if (i && right->digit[0])
        right->negative ^= 1;
}

static void statistics_moment(GuardDecimal *out, const Decimal34 *n, const Decimal34 *sum,
                              const Decimal34 *a, const Decimal34 *b)
{
    uint8_t digits[D34_DOT_DIGITS];
    const StatisticsMoment moment = {n, sum, a, b};
    bool negative = d34_dot_digits(digits, read_moment, &moment, 2);
    finish(out, digits, sizeof(digits), D34_DOT_LOWEST, negative, GUARD_PRECISION);
}

unsigned d34_statistics(Decimal34 *x, Decimal34 *y, const Decimal34 sums[6],
                        const Decimal34 *sample, D34Statistics operation)
{
    const Decimal34 *n = &sums[0], *sx = &sums[1], *sy = &sums[3];
    GuardDecimal count = widen(n), first, second;
    if (!count.digit[0])
        return D34_DOMAIN;
    if (operation == D34_MEAN) {
        first = widen(sx);
        second = widen(sy);
        guard_divide(&first, &first, &count, GUARD_PRECISION);
        guard_divide(&second, &second, &count, GUARD_PRECISION);
    } else {
        if (guard_compare(&count, &one) <= 0)
            return D34_DOMAIN;
        GuardDecimal variance_x, variance_y, covariance;
        statistics_moment(&variance_x, n, &sums[2], sx, sx);
        if (operation != D34_REGRESSION)
            statistics_moment(&variance_y, n, &sums[4], sy, sy);
        if (operation == D34_STDDEV) {
            if (variance_x.negative || variance_y.negative)
                return D34_DOMAIN;
            GuardDecimal divisor;
            guard_add(&divisor, &count, &minus_one, GUARD_PRECISION);
            guard_multiply(&divisor, &count, &divisor, GUARD_PRECISION);
            guard_divide(&first, &variance_x, &divisor, GUARD_PRECISION);
            guard_divide(&second, &variance_y, &divisor, GUARD_PRECISION);
            guard_sqrt(&first, &first, GUARD_PRECISION);
            guard_sqrt(&second, &second, GUARD_PRECISION);
        } else {
            if (!variance_x.digit[0] ||
                (operation == D34_ESTIMATE &&
                 (variance_x.negative || variance_y.negative || !variance_y.digit[0])))
                return D34_DOMAIN;
            statistics_moment(&covariance, n, &sums[5], sx, sy);
            guard_divide(&second, &covariance, &variance_x, GUARD_PRECISION);
            /* Form the intercept numerator exactly before dividing by
             * the centered X sum. A rounded slope can spoil cancellation. */
            statistics_moment(&first, sy, &sums[2], sx, &sums[5]);
            guard_divide(&first, &first, &variance_x, GUARD_PRECISION);
            if (operation == D34_ESTIMATE) {
                GuardDecimal input = widen(sample);
                guard_multiply(&input, &input, &second, GUARD_PRECISION);
                guard_add(&first, &first, &input, GUARD_PRECISION);
                guard_sqrt(&variance_x, &variance_x, GUARD_PRECISION);
                guard_sqrt(&variance_y, &variance_y, GUARD_PRECISION);
                guard_divide(&second, &covariance, &variance_x, GUARD_PRECISION);
                guard_divide(&second, &second, &variance_y, GUARD_PRECISION);
            }
        }
    }
    return narrow(x, &first) | narrow(y, &second);
}

typedef struct {
    const Decimal34 *a[2], *b[2];
    bool subtract;
} ComplexProducts;

static void read_complex_products(const void *context, unsigned i, Decimal34 *a, Decimal34 *b)
{
    const ComplexProducts *products = context;
    *a = *products->a[i];
    *b = *products->b[i];
    if (i && products->subtract && b->digit[0])
        b->negative ^= 1;
}

/* Return a normalized guarded product sum and its scientific exponent.
 * Keep the exponent separate until the quotient or square root is formed. */
static int complex_products(GuardDecimal *out, ComplexProducts products)
{
    uint8_t digits[D34_DOT_DIGITS];
    bool negative = d34_dot_digits(digits, read_complex_products, &products, 2);
    unsigned count = sizeof(digits);
    while (count && !digits[count - 1])
        --count;
    int exponent = count ? D34_DOT_LOWEST + (int)count - 1 : 0;
    finish(out, digits, count, D34_DOT_LOWEST - exponent, negative, GUARD_PRECISION);
    return exponent + out->exponent;
}

static unsigned complex_divide(D34Complex *out, const D34Complex *a, const D34Complex *b)
{
    if (!b->real.digit[0] && !b->imag.digit[0])
        return D34_DOMAIN;
    GuardDecimal denominator, numerator, result;
    int scale = complex_products(&denominator, (ComplexProducts){
        {&b->real, &b->imag}, {&b->real, &b->imag}, false});
    denominator.exponent = 0;
    int exponent = complex_products(&numerator, (ComplexProducts){
        {&a->real, &a->imag}, {&b->real, &b->imag}, false});
    numerator.exponent = 0;
    guard_divide(&result, &numerator, &denominator, GUARD_PRECISION);
    result.exponent += exponent - scale;
    unsigned status = narrow(&out->real, &result);
    exponent = complex_products(&numerator, (ComplexProducts){
        {&a->imag, &a->real}, {&b->real, &b->imag}, true});
    numerator.exponent = 0;
    guard_divide(&result, &numerator, &denominator, GUARD_PRECISION);
    result.exponent += exponent - scale;
    return status | narrow(&out->imag, &result);
}

static unsigned complex_root(D34Complex *out, const D34Complex *a, bool magnitude)
{
    if (!a->real.digit[0] && !a->imag.digit[0]) {
        *out = (D34Complex){0};
        return D34_OK;
    }
    GuardDecimal radius;
    int exponent = complex_products(&radius, (ComplexProducts){
        {&a->real, &a->imag}, {&a->real, &a->imag}, false});
    int odd = exponent % 2 != 0;
    radius.exponent = odd;
    guard_sqrt(&radius, &radius, GUARD_PRECISION);
    radius.exponent += (exponent - odd) / 2;
    if (magnitude) {
        out->imag = (Decimal34){0};
        return narrow(&out->real, &radius);
    }

    GuardDecimal real = widen(&a->real), imag = widen(&a->imag);
    bool negative_real = real.negative;
    real.negative = false;
    guard_add(&radius, &radius, &real, GUARD_PRECISION);
    divide_small(&radius, 2);
    guard_sqrt(&radius, &radius, GUARD_PRECISION);
    GuardDecimal twice;
    guard_add(&twice, &radius, &radius, GUARD_PRECISION);
    if (negative_real) {
        bool negative_imag = imag.negative;
        imag.negative = false;
        guard_divide(&real, &imag, &twice, GUARD_PRECISION);
        radius.negative = negative_imag;
        imag = radius;
    } else {
        real = radius;
        guard_divide(&imag, &imag, &twice, GUARD_PRECISION);
    }
    return narrow(&out->real, &real) | narrow(&out->imag, &imag);
}

static unsigned narrow_complex(D34Complex *out, const GuardDecimal *real, const GuardDecimal *imag)
{
    return narrow(&out->real, real) | narrow(&out->imag, imag);
}

static GuardDecimal guarded_half_pi(void)
{
    GuardDecimal result;
    finish(&result, radian_quadrant, ANGLE_DIGITS, -ANGLE_SCALE, false, GUARD_PRECISION);
    return result;
}

static void guarded_argument(GuardDecimal *out, GuardDecimal x, GuardDecimal y)
{
    bool left = x.negative, below = y.negative;
    const GuardDecimal half_pi = guarded_half_pi();
    if (!x.digit[0]) {
        *out = y.digit[0] ? half_pi : (GuardDecimal){0};
    } else {
        x.negative = y.negative = false;
        guard_divide(out, &y, &x, GUARD_PRECISION);
        arctangent(out, *out, &half_pi);
        if (left) {
            negate_nonzero(out);
            guard_add(out, &half_pi, out, GUARD_PRECISION);
            guard_add(out, &half_pi, out, GUARD_PRECISION);
        }
    }
    if (below)
        negate_nonzero(out);
}

static void guarded_hypot(GuardDecimal *out, const GuardDecimal *x, const GuardDecimal *y)
{
    GuardDecimal square;
    guard_multiply(out, x, x, GUARD_PRECISION);
    guard_multiply(&square, y, y, GUARD_PRECISION);
    guard_add(out, out, &square, GUARD_PRECISION);
    guard_sqrt(out, out, GUARD_PRECISION);
}

static void read_radius_delta(const void *context, unsigned i, Decimal34 *a, Decimal34 *b)
{
    const D34Complex *point = context;
    if (i == 2) {
        *a = (Decimal34){.digit = {1}, .negative = 1};
        *b = (Decimal34){.digit = {1}};
    } else {
        *a = *b = i ? point->imag : point->real;
    }
}

/* Exact x² + y² - 1 before rounding, preserving near-unit residuals. */
static void radius_delta(GuardDecimal *out, const D34Complex *point)
{
    uint8_t digits[D34_DOT_DIGITS];
    bool negative = d34_dot_digits(digits, read_radius_delta, point, 3);
    finish(out, digits, sizeof(digits), D34_DOT_LOWEST, negative, GUARD_PRECISION);
}

static unsigned complex_logarithm(GuardDecimal *real, GuardDecimal *imag, const D34Complex *a)
{
    if (!a->real.digit[0] && !a->imag.digit[0])
        return D34_DOMAIN;
    GuardDecimal x = widen(&a->real), y = widen(&a->imag);
    guarded_argument(imag, x, y);
    if (!x.digit[0] || !y.digit[0]) {
        GuardDecimal axis = x.digit[0] ? x : y;
        axis.negative = false;
        logarithm(real, axis, false);
    } else {
        GuardDecimal delta;
        radius_delta(&delta, a);
        if (!delta.digit[0] || delta.exponent < -1) {
            logarithm_one_plus(real, delta);
            divide_small(real, 2);
        } else {
            guarded_hypot(real, &x, &y);
            logarithm(real, *real, false);
        }
    }
    return D34_OK;
}

/* Split the exponential's scale off so multiplying by a small sine or
 * cosine can still yield an in-range component of an oversized radius. */
static int complex_growth(GuardDecimal *growth, GuardDecimal argument)
{
    if (argument.negative || argument.exponent < 2) {
        exponential_guarded(growth, argument);
        return 0;
    }
    const GuardDecimal bound = {.digit = {7}, .exponent = 2};
    if (guard_compare(&argument, &bound) >= 0) {
        *growth = one;
        return 304;
    }
    divide_small(&argument, 4);
    exponential_guarded(growth, argument);
    int scale = growth->exponent;
    growth->exponent = 0;
    guard_multiply(growth, growth, growth, GUARD_PRECISION);
    guard_multiply(growth, growth, growth, GUARD_PRECISION);
    return 4 * scale;
}

static unsigned complex_exponential(D34Complex *out, GuardDecimal argument,
                                    GuardDecimal phase, unsigned phase_units)
{
    GuardDecimal growth, sine, cosine;
    if (phase_units == ANGLE_LOG10_RADIANS)
        guard_multiply(&argument, &argument, &ln10, GUARD_PRECISION);
    int scale = complex_growth(&growth, argument);
    guarded_circular(&sine, &cosine, &phase, phase_units);
    guard_multiply(&sine, &sine, &growth, GUARD_PRECISION);
    guard_multiply(&cosine, &cosine, &growth, GUARD_PRECISION);
    sine.exponent += scale;
    cosine.exponent += scale;
    return narrow_complex(out, &cosine, &sine);
}

typedef struct { GuardDecimal real, imag; } GuardComplex;

static void guarded_complex_product(GuardComplex *out, const GuardComplex *a, const GuardComplex *b)
{
    GuardComplex result;
    GuardDecimal term;
    guard_multiply(&result.real, &a->real, &b->real, GUARD_PRECISION);
    guard_multiply(&term, &a->imag, &b->imag, GUARD_PRECISION);
    negate_nonzero(&term);
    guard_add(&result.real, &result.real, &term, GUARD_PRECISION);
    guard_multiply(&result.imag, &a->real, &b->imag, GUARD_PRECISION);
    guard_multiply(&term, &a->imag, &b->real, GUARD_PRECISION);
    guard_add(&result.imag, &result.imag, &term, GUARD_PRECISION);
    *out = result;
}

static unsigned small_complex_power(D34Complex *out, GuardComplex base, unsigned count, bool inverse)
{
    GuardComplex result = {.real = one};
    while (count) {
        FC_PROGRESS();
        if (count & 1)
            guarded_complex_product(&result, &result, &base);
        count >>= 1;
        if (count)
            guarded_complex_product(&base, &base, &base);
    }
    if (inverse) {
        GuardDecimal total, square;
        guard_multiply(&total, &result.real, &result.real, GUARD_PRECISION);
        guard_multiply(&square, &result.imag, &result.imag, GUARD_PRECISION);
        guard_add(&total, &total, &square, GUARD_PRECISION);
        guard_divide(&result.real, &result.real, &total, GUARD_PRECISION);
        guard_divide(&result.imag, &result.imag, &total, GUARD_PRECISION);
        negate_nonzero(&result.imag);
    }
    return narrow_complex(out, &result.real, &result.imag);
}

static unsigned complex_power_wide(D34Complex *out, const D34Complex *a, const D34Complex *b)
{
    if (!a->real.digit[0] && !a->imag.digit[0]) {
        *out = (D34Complex){0};
        return b->real.digit[0] && !b->real.negative ? D34_OK : D34_DOMAIN;
    }
    GuardDecimal u = widen(&b->real), v = widen(&b->imag);
    if (!v.digit[0]) {
        if (!u.digit[0]) {
            *out = (D34Complex){.real = {.digit = {1}}};
            return D34_OK;
        }
        if (!a->imag.digit[0] && (!a->real.negative || integer_parity(&b->real) >= 0)) {
            out->imag = (Decimal34){0};
            return d34_power(&out->real, &a->real, &b->real);
        }
        if (guard_compare(&u, &one) == 0) {
            *out = *a;
            return D34_OK;
        }
        if (guard_compare(&u, &minus_one) == 0) {
            const D34Complex identity = {.real = {.digit = {1}}};
            return complex_divide(out, &identity, a);
        }
        const GuardDecimal two = {.digit = {2}}, half = {.digit = {5}, .exponent = -1};
        if (guard_compare(&u, &two) == 0)
            return d34_complex(out, a, a, D34_C_MULTIPLY);
        if (guard_compare(&u, &half) == 0)
            return complex_root(out, a, false);
        if (u.exponent >= 0 && u.exponent <= 2 && integer_parity(&b->real) >= 0) {
            unsigned count = 0;
            for (int i = 0; i <= u.exponent; ++i)
                count = 10 * count + u.digit[i];
            GuardComplex base = {widen(&a->real), widen(&a->imag)};
            int largest = !a->imag.digit[0] || (a->real.digit[0] && a->real.exponent > a->imag.exponent)
                          ? a->real.exponent : a->imag.exponent;
            /* Bound both the power and its squared modulus for inversion. */
            if (largest * (int)count >= -90 && (largest + 1) * (int)count <= 90)
                return small_complex_power(out, base, count, u.negative);
        }
    }

    GuardDecimal radius, angle, phase, term;
    complex_logarithm(&radius, &angle, a);
    Decimal34 absolute_real = a->real, absolute_imag = a->imag;
    absolute_real.negative = absolute_imag.negative = false;
    bool diagonal = d34_compare(&absolute_real, &absolute_imag) == 0;
    if (!v.digit[0] && (!a->real.digit[0] || !a->imag.digit[0] || diagonal)) {
        /* Along axes and diagonals the phase is an exact multiple of pi/4. */
        GuardDecimal octant = integer(diagonal ? (a->real.negative ? 3 : 1)
                                               : a->imag.digit[0] ? 2 : 4);
        guard_multiply(&phase, &u, &octant, GUARD_PRECISION);
        divide_small(&phase, 4);
        if (a->imag.negative)
            negate_nonzero(&phase);
        guard_multiply(&radius, &radius, &u, GUARD_PRECISION);
        return complex_exponential(out, radius, phase, ANGLE_HALF_TURNS);
    }
    if (!a->imag.digit[0] && !a->real.negative && a->real.digit[0] == 1) {
        unsigned i = 1;
        while (i < D34_DIGITS && !a->real.digit[i])
            ++i;
        if (i == D34_DIGITS) {
            GuardDecimal decade = integer(a->real.exponent);
            guard_multiply(&radius, &u, &decade, GUARD_PRECISION);
            guard_multiply(&phase, &v, &decade, GUARD_PRECISION);
            return complex_exponential(out, radius, phase, ANGLE_LOG10_RADIANS);
        }
    }
    guard_multiply(&phase, &u, &angle, GUARD_PRECISION);
    guard_multiply(&term, &v, &radius, GUARD_PRECISION);
    /* Reducing an already-rounded large phase would lose significant
     * digits even when the final result is small due to cancellation. */
    if ((phase.digit[0] && phase.exponent > 12) || (term.digit[0] && term.exponent > 12))
        return D34_PHASE_LIMIT;
    guard_add(&phase, &phase, &term, GUARD_PRECISION);
    guard_multiply(&term, &v, &angle, GUARD_PRECISION);
    negate_nonzero(&term);
    guard_multiply(&radius, &radius, &u, GUARD_PRECISION);
    guard_add(&radius, &radius, &term, GUARD_PRECISION);
    return complex_exponential(out, radius, phase, ANGLE_RADIANS);
}

static unsigned complex_circular_wide(GuardDecimal *real, GuardDecimal *imag,
                                      GuardDecimal x, GuardDecimal y, D34Circular op)
{
    GuardDecimal sine, cosine, sh, ch;
    guarded_circular(&sine, &cosine, &x, ANGLE_RADIANS);
    if (op == D34_TAN && !y.digit[0]) {
        *imag = (GuardDecimal){0};
        return guard_divide(real, &sine, &cosine, GUARD_PRECISION) == D34_DOMAIN
             ? D34_DOMAIN : D34_OK;
    }
    bool below = y.negative;
    y.negative = false;
    int scale = 0;
    if (guard_compare(&y, &one) <= 0) {
        paired_series(&sh, &ch, &y, false);
        if (op == D34_TAN) {
            GuardDecimal divisor;
            guard_multiply(&divisor, &cosine, &cosine, GUARD_PRECISION);
            guard_multiply(imag, &sh, &sh, GUARD_PRECISION);
            guard_add(&divisor, &divisor, imag, GUARD_PRECISION);
            if (!divisor.digit[0])
                return D34_DOMAIN;
            guard_multiply(real, &sine, &cosine, GUARD_PRECISION);
            guard_multiply(imag, &sh, &ch, GUARD_PRECISION);
            guard_divide(real, real, &divisor, GUARD_PRECISION);
            guard_divide(imag, imag, &divisor, GUARD_PRECISION);
        }
    } else if (op == D34_TAN) {
        /* Use t = exp(-2|y|) to avoid an overflowing denominator. */
        GuardDecimal t, complement, divisor, correction;
        guard_add(&t, &y, &y, GUARD_PRECISION);
        negate_nonzero(&t);
        exponential_guarded(&t, t);
        guard_multiply(&correction, &cosine, &cosine, GUARD_PRECISION);
        guard_multiply(&correction, &correction, &t, GUARD_PRECISION);
        guard_add(&correction, &correction, &correction, GUARD_PRECISION);
        guard_add(&correction, &correction, &correction, GUARD_PRECISION);
        negate_nonzero(&t);
        guard_add(&complement, &one, &t, GUARD_PRECISION);
        guard_multiply(&divisor, &complement, &complement, GUARD_PRECISION);
        guard_add(&divisor, &divisor, &correction, GUARD_PRECISION);
        negate_nonzero(&t);
        guard_add(imag, &one, &t, GUARD_PRECISION);
        guard_multiply(imag, imag, &complement, GUARD_PRECISION);
        guard_divide(imag, imag, &divisor, GUARD_PRECISION);
        guard_multiply(real, &sine, &cosine, GUARD_PRECISION);
        guard_multiply(real, real, &t, GUARD_PRECISION);
        guard_add(real, real, real, GUARD_PRECISION);
        guard_add(real, real, real, GUARD_PRECISION);
        guard_divide(real, real, &divisor, GUARD_PRECISION);
    } else {
        GuardDecimal growth, decay = {0};
        scale = complex_growth(&growth, y);
        if (!scale)
            guard_divide(&decay, &one, &growth, GUARD_PRECISION);
        guard_add(&ch, &growth, &decay, GUARD_PRECISION);
        negate_nonzero(&decay);
        guard_add(&sh, &growth, &decay, GUARD_PRECISION);
        divide_small(&ch, 2);
        divide_small(&sh, 2);
    }
    if (op != D34_TAN) {
        guard_multiply(real, op == D34_SIN ? &sine : &cosine, &ch, GUARD_PRECISION);
        guard_multiply(imag, op == D34_SIN ? &cosine : &sine, &sh, GUARD_PRECISION);
        real->exponent += scale;
        imag->exponent += scale;
    }
    if (below != (op == D34_COS))
        negate_nonzero(imag);
    return D34_OK;
}

/* Keep |(|z+1|+|z-1|)/2 - 1| and its distance from |x| without
 * subtracting nearly equal square roots. */
static void complex_inverse_arc(GuardDecimal *real, GuardDecimal *imag,
                                GuardDecimal x, GuardDecimal y, D34ComplexOp op)
{
    bool left = x.negative, below = y.negative;
    x.negative = y.negative = false;
    GuardDecimal distance, plus, minus, correction = {0};
    guard_add(&distance, &x, &minus_one, GUARD_PRECISION);
    guard_add(&plus, &x, &one, GUARD_PRECISION);
    minus = distance;
    minus.negative = false;
    if (y.digit[0]) {
        GuardDecimal square, term;
        guard_multiply(&square, &y, &y, GUARD_PRECISION);
        guarded_hypot(&term, &plus, &y);
        guard_add(&term, &term, &plus, GUARD_PRECISION);
        guard_divide(&correction, &square, &term, GUARD_PRECISION);
        guarded_hypot(&term, &minus, &y);
        guard_add(&term, &term, &minus, GUARD_PRECISION);
        guard_divide(&term, &square, &term, GUARD_PRECISION);
        guard_add(&correction, &correction, &term, GUARD_PRECISION);
        divide_small(&correction, 2);
    }
    GuardDecimal above_one = correction, adjacent = correction;
    if (distance.negative)
        guard_add(&adjacent, &adjacent, &minus, GUARD_PRECISION);
    else
        guard_add(&above_one, &above_one, &distance, GUARD_PRECISION);
    guard_add(&plus, &plus, &above_one, GUARD_PRECISION);
    guard_multiply(&adjacent, &adjacent, &plus, GUARD_PRECISION);
    guard_sqrt(&adjacent, &adjacent, GUARD_PRECISION);
    const GuardDecimal two = {.digit = {2}};
    guard_add(&plus, &above_one, &two, GUARD_PRECISION);
    guard_multiply(&plus, &plus, &above_one, GUARD_PRECISION);
    guard_sqrt(&plus, &plus, GUARD_PRECISION);
    guard_add(&plus, &plus, &above_one, GUARD_PRECISION);
    GuardDecimal height;
    logarithm_one_plus(&height, plus);
    x.negative = left && x.digit[0];
    if (op == D34_C_ACOSH) {
        *real = height;
        guarded_argument(imag, x, adjacent);
        if (below)
            negate_nonzero(imag);
    } else {
        bool negative_height = below || (!y.digit[0] && !left);
        *imag = height;
        if (op == D34_C_ASIN)
            guarded_argument(real, adjacent, x);
        else
            guarded_argument(real, x, adjacent);
        if (negative_height == (op == D34_C_ASIN))
            negate_nonzero(imag);
    }
}

static unsigned complex_inverse_tangent(GuardDecimal *real, GuardDecimal *imag,
                                        const D34Complex *a)
{
    GuardDecimal x = widen(&a->real), y = widen(&a->imag);
    bool below = y.negative;
    y.negative = false;
    GuardDecimal divisor, square;
    guard_add(&divisor, &y, &minus_one, GUARD_PRECISION);
    guard_multiply(&divisor, &divisor, &divisor, GUARD_PRECISION);
    guard_multiply(&square, &x, &x, GUARD_PRECISION);
    guard_add(&divisor, &divisor, &square, GUARD_PRECISION);
    if (!divisor.digit[0])
        return D34_DOMAIN;

    GuardDecimal delta;
    radius_delta(&delta, a);
    negate_nonzero(&delta);
    guard_add(&x, &x, &x, GUARD_PRECISION);
    guarded_argument(real, delta, x);
    if (!x.digit[0] && delta.negative && below)
        negate_nonzero(real);
    divide_small(real, 2);
    if (!y.digit[0]) {
        *imag = (GuardDecimal){0};
    } else {
        guard_add(&y, &y, &y, GUARD_PRECISION);
        guard_add(&y, &y, &y, GUARD_PRECISION);
        guard_divide(&y, &y, &divisor, GUARD_PRECISION);
        logarithm_one_plus(imag, y);
        divide_small(imag, 4);
        if (below)
            negate_nonzero(imag);
    }
    return D34_OK;
}

static unsigned complex_log_result(D34Complex *out, const D34Complex *a, bool common)
{
    GuardDecimal real, imag;
    unsigned status = complex_logarithm(&real, &imag, a);
    if (status)
        return status;
    if (common) {
        guard_divide(&real, &real, &ln10, GUARD_PRECISION);
        guard_divide(&imag, &imag, &ln10, GUARD_PRECISION);
    }
    return narrow_complex(out, &real, &imag);
}

static unsigned complex_exp_result(D34Complex *out, const D34Complex *a, bool common)
{
    if (common && !a->imag.digit[0]) {
        out->imag = (Decimal34){0};
        return d34_exp10(&out->real, &a->real);
    }
    return complex_exponential(out, widen(&a->real), widen(&a->imag),
                               common ? ANGLE_LOG10_RADIANS : ANGLE_RADIANS);
}

static unsigned complex_trig_wide(D34Complex *out, const D34Complex *a, D34ComplexOp op)
{
    GuardDecimal real, imag;
    D34Complex rotated;
    bool rotate = op == D34_C_SINH || op == D34_C_COSH || op == D34_C_TANH ||
                  op == D34_C_ASINH || op == D34_C_ATANH;
    if (rotate) {
        rotated = (D34Complex){a->imag, a->real};
        if (rotated.real.digit[0])
            rotated.real.negative ^= 1;
        a = &rotated;
    }
    GuardDecimal x = widen(&a->real), y = widen(&a->imag);
    unsigned status = D34_OK;
    if ((op >= D34_C_SIN && op <= D34_C_TAN) || (op >= D34_C_SINH && op <= D34_C_TANH)) {
        D34Circular circular = op <= D34_C_TAN ? op - D34_C_SIN : op - D34_C_SINH;
        status = complex_circular_wide(&real, &imag, x, y, circular);
    } else if (op == D34_C_ATAN || op == D34_C_ATANH) {
        status = complex_inverse_tangent(&real, &imag, a);
    } else {
        complex_inverse_arc(&real, &imag, x, y, op == D34_C_ASINH ? D34_C_ASIN : op);
    }
    if (status)
        return status;
    if (rotate && op != D34_C_COSH) {
        negate_nonzero(&real);
        return narrow_complex(out, &imag, &real);
    }
    return narrow_complex(out, &real, &imag);
}

unsigned d34_complex(D34Complex *out, const D34Complex *a, const D34Complex *b, D34ComplexOp operation)
{
    if (operation >= D34_C_SIN)
        return complex_trig_wide(out, a, operation);
    if (operation == D34_C_POWER)
        return complex_power_wide(out, a, b);
    if (operation == D34_C_LN || operation == D34_C_LOG10)
        return complex_log_result(out, a, operation == D34_C_LOG10);
    if (operation == D34_C_EXP || operation == D34_C_EXP10)
        return complex_exp_result(out, a, operation == D34_C_EXP10);
    if (operation == D34_C_DIVIDE)
        return complex_divide(out, a, b);
    if (operation == D34_C_SQRT || operation == D34_C_ABS)
        return complex_root(out, a, operation == D34_C_ABS);
    if (operation == D34_C_MULTIPLY) {
        const ComplexProducts real = {{&a->real, &a->imag}, {&b->real, &b->imag}, true};
        const ComplexProducts imag = {{&a->real, &a->imag}, {&b->imag, &b->real}, false};
        unsigned status = d34_dot_read(&out->real, read_complex_products, &real, 2, D34_EXTENDED);
        return status | d34_dot_read(&out->imag, read_complex_products, &imag, 2, D34_EXTENDED);
    }
    D34Complex right = *b;
    if (operation == D34_C_SUBTRACT) {
        if (right.real.digit[0])
            right.real.negative ^= 1;
        if (right.imag.digit[0])
            right.imag.negative ^= 1;
    }
    return d34_add(&out->real, &a->real, &right.real, D34_EXTENDED) |
           d34_add(&out->imag, &a->imag, &right.imag, D34_EXTENDED);
}

#include "decimal34_numerics.inc"
