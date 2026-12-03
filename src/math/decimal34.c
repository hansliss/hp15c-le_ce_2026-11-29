#include "decimal34.h"
#include "progress.h"

#include <stdbool.h>

#define DECIMAL_EXPONENT_LIMIT 99
#include "decimal_arithmetic.inc"

/* Scale the low digits by 0.6, rounding at the input's last place. */
static void pack_sixtieths(uint8_t *digits, int count)
{
    if (count <= 0)
        return;
    if (count > D34_DIGITS)
        count = D34_DIGITS;
    unsigned first = 6 * digits[0];
    unsigned carry = divide_by_ten(first);
    for (int i = 1; i < count; ++i) {
        unsigned product = 6 * digits[i] + carry;
        carry = divide_by_ten(product);
        digits[i - 1] = product - 10 * carry;
    }
    digits[count - 1] = carry;
    if (first % 10 >= 5) {
        int i = 0;
        while (digits[i] == 9)
            digits[i++] = 0;
        ++digits[i];
    }
}

unsigned d34_convert_hours(Decimal34 *out, const Decimal34 *value, bool to_hms)
{
    int lowest = value->exponent - (D34_DIGITS - 1);
    if (!value->digit[0] || lowest >= 0) {
        *out = *value;
        return D34_OK;
    }

    uint8_t digits[D34_DIGITS + 2];
    if (to_hms) {
        for (unsigned i = 0; i < D34_DIGITS; ++i)
            digits[i] = value->digit[D34_DIGITS - 1 - i];
        /* Each packed stage keeps the same decimal place for rounding. */
        pack_sixtieths(digits, -lowest);
        pack_sixtieths(digits, -lowest - 2);
        return finish(out, digits, D34_DIGITS, lowest, value->negative, D34_EXTENDED);
    }

    /* Compute 9*hours + 15*packed minutes + 25*packed seconds exactly. */
    unsigned carry = 0;
    for (unsigned i = 0; i < D34_DIGITS; ++i) {
        int place = lowest + (int)i;
        unsigned weight = place >= 0 ? 9 : place >= -2 ? 15 : 25;
        unsigned term = weight * value->digit[D34_DIGITS - 1 - i] + carry;
        carry = divide_by_ten(term);
        digits[i] = term - 10 * carry;
    }
    digits[D34_DIGITS] = carry % 10;
    digits[D34_DIGITS + 1] = carry / 10;

    uint8_t quotient[D34_DIGITS + 1];
    unsigned remainder = 0, written = 0;
    int leading = 0;
    for (int i = sizeof(digits) - 1; written < sizeof(quotient); --i) {
        unsigned term = remainder * 10 + (i >= 0 ? digits[i] : 0);
        unsigned digit = term / 9;
        remainder = term - 9 * digit;
        if (!written) {
            if (!digit)
                continue;
            leading = lowest + i;
        }
        quotient[sizeof(quotient) - 1 - written++] = digit;
    }
    return finish(out, quotient, sizeof(quotient), leading - D34_DIGITS,
                  value->negative, D34_EXTENDED);
}

static unsigned divide_coefficient(Decimal34 *out, const uint8_t *numerator, unsigned count,
                                    int lowest, const Decimal34 *divisor_value, bool negative)
{
    if (!divisor_value->digit[0])
        return D34_DOMAIN;
    while (count && !numerator[count - 1])
        --count;
    if (!count) {
        *out = (Decimal34){0};
        return D34_OK;
    }

    uint8_t quotient[D34_DIGITS + 1];
    Digits remainder = {0}, divisor = {0};
    for (unsigned i = 0; i < D34_DIGITS; ++i)
        divisor[i] = divisor_value->digit[D34_DIGITS - 1 - i];

    /* Divide the exact difference before rounding, even when a tiny term
     * decides which side of a midpoint the quotient falls on. */
    int exponent = 0;
    unsigned written = 0;
    for (int position = (int)count - 1; written < sizeof(quotient); --position) {
        append_digit(remainder, position >= 0 ? numerator[position] : 0);
        unsigned digit = divide_digit(remainder, divisor);
        if (!written) {
            if (!digit)
                continue;
            exponent = position + lowest - (divisor_value->exponent - (D34_DIGITS - 1));
        }
        quotient[sizeof(quotient) - 1 - written++] = digit;
    }
    return finish(out, quotient, sizeof(quotient), exponent - D34_DIGITS,
                  negative != divisor_value->negative, D34_EXTENDED);
}
unsigned d34_delta_percent(Decimal34 *out, const Decimal34 *base, const Decimal34 *value)
{
    if (!base->digit[0])
        return D34_DOMAIN;
    if (!value->digit[0]) {
        *out = (Decimal34){.digit = {1}, .exponent = 2, .negative = 1};
        return D34_OK;
    }

    Decimal34 negative_base = *base;
    negative_base.negative ^= 1;
    const Decimal34 *major = value, *minor = &negative_base;
    if (compare_magnitude(major, minor) < 0) {
        major = &negative_base;
        minor = value;
    }
    uint8_t numerator[ADD_DIGITS];
    unsigned count = sum_digits(numerator, major, minor);
    return divide_coefficient(out, numerator, count, minor->exponent - (D34_DIGITS - 1) + 2,
                              base, major->negative);
}

enum { COUNT_DIGITS = EXPONENT_LIMIT + 1 };

static bool integer_digits(uint8_t *digits, const Decimal34 *value)
{
    if (!value->digit[0])
        return true;
    if (value->negative || value->exponent < 0)
        return false;
    for (int i = 0; i < D34_DIGITS; ++i) {
        int place = value->exponent - i;
        if (place >= 0)
            digits[place] = value->digit[i];
        else if (value->digit[i])
            return false;
    }
    return true;
}

static unsigned used_digits(const uint8_t *digits, unsigned count)
{
    while (count && !digits[count - 1])
        --count;
    return count;
}

static void increment_integer(uint8_t *digits)
{
    unsigned i = 0;
    while (digits[i] == 9)
        digits[i++] = 0;
    ++digits[i];
}

static unsigned counting_overflow(Decimal34 *out)
{
    const uint8_t one = 1;
    return finish(out, &one, 1, COUNT_DIGITS, false, D34_EXTENDED);
}

unsigned d34_counting(Decimal34 *out, const Decimal34 *n, const Decimal34 *k, bool combination)
{
    uint8_t population[COUNT_DIGITS] = {0}, selection[COUNT_DIGITS] = {0};
    if (d34_compare(n, k) < 0 || !integer_digits(population, n) ||
        !integer_digits(selection, k))
        return D34_DOMAIN;

    subtract(population, selection, COUNT_DIGITS);
    uint8_t *factor = population, *steps = selection;
    if (combination && compare(population, selection, COUNT_DIGITS) < 0) {
        factor = selection;
        steps = population;
    }
    if (used_digits(steps, COUNT_DIGITS) > 3)
        return counting_overflow(out);
    unsigned count = 100 * steps[2] + 10 * steps[1] + steps[0];
    /* Beyond this bound, even C(2k,k) or k! exceeds the exponent range. */
    if (count >= 340)
        return counting_overflow(out);

    uint8_t result[COUNT_DIGITS] = {1}, product[2 * COUNT_DIGITS];
    unsigned result_count = 1;
    for (unsigned step = 1; step <= count; ++step) {
        increment_integer(factor);
        unsigned factor_count = used_digits(factor, COUNT_DIGITS);
        unsigned product_count = result_count + factor_count;
        for (unsigned i = 0; i < product_count; ++i)
            product[i] = 0;
        for (unsigned i = 0; i < factor_count; ++i) {
            unsigned carry = 0;
            if (!factor[i])
                continue;
            for (unsigned j = 0; j < result_count; ++j) {
                unsigned term = factor[i] * result[j] + product[i + j] + carry;
                carry = divide_by_ten(term);
                product[i + j] = term - 10 * carry;
            }
            product[i + result_count] = carry;
        }
        if (combination) {
            /* Each intermediate is an integer binomial coefficient. */
            unsigned remainder = 0;
            for (unsigned i = product_count; i--;) {
                unsigned term = 10 * remainder + product[i];
                product[i] = term / step;
                remainder = term - product[i] * step;
            }
        }
        result_count = used_digits(product, product_count);
        if (result_count > COUNT_DIGITS)
            return counting_overflow(out);
        for (unsigned i = 0; i < result_count; ++i)
            result[i] = product[i];
    }
    return finish(out, result, result_count, 0, false, D34_EXTENDED);
}

unsigned d34_product_read(Decimal34 *out, D34ReadValue read, const void *context, unsigned count)
{
    if (!count) {
        *out = (Decimal34){.digit = {1}};
        return D34_OK;
    }
    uint8_t buffers[2][count * D34_DIGITS];
    uint8_t *product = buffers[0], *next = buffers[1];
    product[0] = 1;
    unsigned used = 1;
    int lowest = 0;
    bool negative = false;
    for (unsigned term = 0; term < count; ++term) {
        Decimal34 value;
        read(context, term, &value);
        if (!value.digit[0]) {
            *out = (Decimal34){0};
            return D34_OK;
        }

        /* The first multiplication is by one, so it needs only 34 digits. */
        for (unsigned i = 0; i < used + D34_DIGITS - (term == 0); ++i)
            next[i] = 0;
        if (!term) {
            for (unsigned i = 0; i < D34_DIGITS; ++i)
                next[i] = value.digit[D34_DIGITS - i - 1];
        } else {
            for (unsigned i = 0; i < D34_DIGITS; ++i) {
                unsigned digit = value.digit[D34_DIGITS - i - 1], carry = 0;
                if (!digit)
                    continue;
                for (unsigned j = 0; j < used; ++j) {
                    unsigned partial = digit * product[j] + next[i + j] + carry;
                    carry = divide_by_ten(partial);
                    next[i + j] = partial - 10 * carry;
                }
                next[i + used] = carry;
            }
        }
        used = used_digits(next, used + D34_DIGITS - (term == 0));
        lowest += value.exponent - (D34_DIGITS - 1);
        negative ^= value.negative;
        uint8_t *swap = product;
        product = next;
        next = swap;
    }
    return finish(out, product, used, lowest, negative, D34_EXTENDED);
}

bool d34_dot_digits(uint8_t sum[D34_DOT_DIGITS], D34ReadPair read,
                    const void *context, unsigned count)
{
    /* Leave room for carry and the sign of a ten's-complement total. */
    for (unsigned i = 0; i < D34_DOT_DIGITS; ++i)
        sum[i] = 0;
    for (unsigned i = 0; i < count; ++i) {
        FC_PROGRESS();
        Decimal34 a, b;
        read(context, i, &a, &b);
        if (!a.digit[0] || !b.digit[0])
            continue;
        uint8_t digits[2 * D34_DIGITS];
        product_digits(digits, &a, &b);
        unsigned shift = a.exponent + b.exponent + 2 * EXPONENT_LIMIT;
        int sign = a.negative == b.negative ? 1 : -1;
        int carry = 0;
        unsigned j = 0;
        for (; j < sizeof(digits) || (carry && shift + j < D34_DOT_DIGITS); ++j) {
            int value = sum[shift + j] + carry;
            if (j < sizeof(digits))
                value += sign * digits[j];
            carry = 0;
            if (value < 0) {
                value += 10;
                carry = -1;
            } else if (value >= 10) {
                value -= 10;
                carry = 1;
            }
            sum[shift + j] = value;
        }
    }
    bool negative = sum[D34_DOT_DIGITS - 1] == 9;
    if (negative) {
        unsigned carry = 1;
        for (unsigned i = 0; i < D34_DOT_DIGITS; ++i) {
            unsigned digit = 9 - sum[i] + carry;
            carry = digit == 10;
            sum[i] = digit - carry * 10;
        }
    }
    return negative;
}

unsigned d34_dot_read(Decimal34 *out, D34ReadPair read, const void *context,
                      unsigned count, D34Precision precision)
{
    uint8_t sum[D34_DOT_DIGITS];
    bool negative = d34_dot_digits(sum, read, context, count);
    return finish(out, sum, D34_DOT_DIGITS, D34_DOT_LOWEST, negative, precision);
}

unsigned d34_dot_divide_read(Decimal34 *out, D34ReadPair read, const void *context,
                             unsigned count, const Decimal34 *divisor)
{
    uint8_t sum[D34_DOT_DIGITS];
    bool negative = d34_dot_digits(sum, read, context, count);
    return divide_coefficient(out, sum, D34_DOT_DIGITS, D34_DOT_LOWEST, divisor, negative);
}

typedef struct {
    const Decimal34 *a, *b;
} Decimal34Vectors;

static void read_vectors(const void *context, unsigned index, Decimal34 *a, Decimal34 *b)
{
    const Decimal34Vectors *vectors = context;
    *a = vectors->a[index];
    *b = vectors->b[index];
}

unsigned d34_dot(Decimal34 *out, const Decimal34 *a, const Decimal34 *b, unsigned count,
                 D34Precision precision)
{
    const Decimal34Vectors vectors = {a, b};
    return d34_dot_read(out, read_vectors, &vectors, count, precision);
}

void d34_pack(Decimal34Stored *out, const Decimal34 *value, unsigned pivot)
{
    *out = (Decimal34Stored){0};
    for (unsigned i = 0; i < D34_DIGITS; ++i) {
        unsigned carry = value->digit[i];
        for (unsigned j = 0; j < 15; ++j) {
            unsigned byte = 10 * out->bytes[j] + carry;
            out->bytes[j] = byte;
            carry = byte >> 8;
        }
    }
    unsigned exponent = value->exponent + EXPONENT_LIMIT;
    out->bytes[14] |= (value->negative << 1) | (exponent << 2);
    out->bytes[15] = (exponent >> 6) | (pivot << 2);
}

unsigned d34_unpack(Decimal34 *out, const Decimal34Stored *stored)
{
    Decimal34Stored work = *stored;
    unsigned exponent = (work.bytes[14] >> 2) | ((work.bytes[15] & 3) << 6);
    *out = (Decimal34){.negative = (work.bytes[14] >> 1) & 1,
                       .exponent = (int)exponent - EXPONENT_LIMIT};
    work.bytes[14] &= 1;
    for (unsigned i = D34_DIGITS; i--;) {
        unsigned carry = 0;
        for (unsigned j = 15; j--;) {
            unsigned byte = 256 * carry + work.bytes[j];
            unsigned quotient = divide_by_ten(byte);
            work.bytes[j] = quotient;
            carry = byte - quotient * 10;
        }
        out->digit[i] = carry;
    }
    return work.bytes[15] >> 2;
}
