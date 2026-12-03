/* Scratch digits in arithmetic run from least to most significant.
 * Addition can align exactly across the calculator's entire exponent range. */
enum { EXPONENT_LIMIT = DECIMAL_EXPONENT_LIMIT, ADD_DIGITS = 2 * EXPONENT_LIMIT + D34_DIGITS + 1 };

/* All callers divide unsigned values below 2560. The reciprocal
 * multiply gives the exact quotient in that range on ARM7. */
static unsigned divide_by_ten(unsigned value)
{
    return value * 6554u >> 16;
}

static unsigned finish(Decimal34 *out, const uint8_t *digit, unsigned count,
                       int lowest_exponent, bool negative, D34Precision precision)
{
    while (count && !digit[count - 1])
        --count;
    *out = (Decimal34){0};
    if (!count)
        return D34_OK;
    int exponent = lowest_exponent + (int)count - 1;
    unsigned precision_digits = precision == D34_CLASSIC ? D34_CLASSIC : D34_DIGITS;
    unsigned n = count < precision_digits ? count : precision_digits;
    for (unsigned i = 0; i < n; ++i)
        out->digit[i] = digit[count - i - 1];
    if (count > precision_digits && digit[count - precision_digits - 1] >= 5) {
        unsigned i = precision_digits;
        while (i && out->digit[i - 1] == 9)
            out->digit[--i] = 0;
        if (i) {
            ++out->digit[i - 1];
        } else {
            out->digit[0] = 1;
            ++exponent;
        }
    }
    if (exponent < -EXPONENT_LIMIT) {
        *out = (Decimal34){0};
        return D34_OK;
    }
    out->negative = negative;
    if (exponent > EXPONENT_LIMIT) {
        for (unsigned i = 0; i < precision_digits; ++i)
            out->digit[i] = 9;
        out->exponent = EXPONENT_LIMIT;
        return D34_OVERFLOW;
    }
    out->exponent = exponent;
    return D34_OK;
}

static int compare_magnitude(const Decimal34 *a, const Decimal34 *b)
{
    if (a->exponent != b->exponent)
        return a->exponent - b->exponent;
    for (unsigned i = 0; i < D34_DIGITS; ++i)
        if (a->digit[i] != b->digit[i])
            return a->digit[i] - b->digit[i];
    return 0;
}

int d34_compare(const Decimal34 *a, const Decimal34 *b)
{
    if (!a->digit[0])
        return b->digit[0] ? (b->negative ? 1 : -1) : 0;
    if (!b->digit[0])
        return a->negative ? -1 : 1;
    if (a->negative != b->negative)
        return a->negative ? -1 : 1;
    int relation = compare_magnitude(a, b);
    return a->negative ? -relation : relation;
}

/* The caller orders the inputs by magnitude. */
static unsigned sum_digits(uint8_t *digits, const Decimal34 *a, const Decimal34 *b)
{
    unsigned shift = a->exponent - b->exponent;
    int carry = 0;
    int sign = a->negative == b->negative ? 1 : -1;
    unsigned count = shift + D34_DIGITS;
    for (unsigned i = 0; i < count; ++i) {
        int value = carry;
        if (i >= shift)
            value += a->digit[count - i - 1];
        if (i < D34_DIGITS)
            value += sign * b->digit[D34_DIGITS - i - 1];
        carry = 0;
        if (value < 0) {
            value += 10;
            carry = -1;
        } else if (value >= 10) {
            value -= 10;
            carry = 1;
        }
        digits[i] = value;
    }
    if (carry > 0)
        digits[count++] = carry;
    return count;
}

unsigned d34_add(Decimal34 *out, const Decimal34 *a, const Decimal34 *b, D34Precision precision)
{
    if (!a->digit[0] || !b->digit[0]) {
        *out = a->digit[0] ? *a : *b;
        return D34_OK;
    }
    if (compare_magnitude(a, b) < 0) {
        const Decimal34 *swap = a;
        a = b;
        b = swap;
    }
#ifdef DECIMAL_GUARD_ADD
    /* At full working precision, even the denser spacing immediately
     * below a power of ten is too large for this addend to change rounding. */
    if (a->exponent - b->exponent > D34_DIGITS + 1) {
        *out = *a;
        return D34_OK;
    }
    uint8_t digits[2 * D34_DIGITS + 2];
#else
    uint8_t digits[ADD_DIGITS];
#endif
    unsigned count = sum_digits(digits, a, b);
    return finish(out, digits, count, b->exponent - (D34_DIGITS - 1), a->negative, precision);
}

static void product_digits(uint8_t digits[2 * D34_DIGITS],
                           const Decimal34 *a, const Decimal34 *b)
{
    for (unsigned i = 0; i < 2 * D34_DIGITS; ++i)
        digits[i] = 0;
    for (unsigned i = 0; i < D34_DIGITS; ++i) {
        unsigned x = a->digit[D34_DIGITS - 1 - i];
        if (!x)
            continue;
        unsigned carry = 0;
        for (unsigned j = 0; j < D34_DIGITS; ++j) {
            unsigned product = x * b->digit[D34_DIGITS - 1 - j] + digits[i + j] + carry;
            carry = divide_by_ten(product);
            digits[i + j] = product - 10 * carry;
        }
        digits[i + D34_DIGITS] = carry;
    }
}

unsigned d34_multiply(Decimal34 *out, const Decimal34 *a, const Decimal34 *b, D34Precision precision)
{
    uint8_t digits[2 * D34_DIGITS];
    product_digits(digits, a, b);
    return finish(out, digits, sizeof(digits), a->exponent + b->exponent - 2 * (D34_DIGITS - 1),
                  a->negative != b->negative, precision);
}

enum { SCRATCH_DIGITS = D34_DIGITS + 3 };
typedef uint8_t Digits[SCRATCH_DIGITS];

static int compare(const uint8_t *a, const uint8_t *b, unsigned count)
{
    for (unsigned i = count; i--;)
        if (a[i] != b[i])
            return a[i] - b[i];
    return 0;
}

static void subtract(uint8_t *a, const uint8_t *b, unsigned count)
{
    int borrow = 0;
    for (unsigned i = 0; i < count; ++i) {
        int value = a[i] - b[i] - borrow;
        borrow = value < 0;
        a[i] = value + 10 * borrow;
    }
}

static void append_digit(Digits a, unsigned value)
{
    for (unsigned i = SCRATCH_DIGITS - 1; i; --i)
        a[i] = a[i - 1];
    a[0] = value;
}

static unsigned divide_digit(Digits remainder, const Digits divisor)
{
    unsigned digit = 0;
    while (compare(remainder, divisor, SCRATCH_DIGITS) >= 0) {
        subtract(remainder, divisor, SCRATCH_DIGITS);
        ++digit;
    }
    return digit;
}

unsigned d34_divide(Decimal34 *out, const Decimal34 *a, const Decimal34 *b, D34Precision precision)
{
    if (!b->digit[0])
        return D34_DOMAIN;
    if (!a->digit[0]) {
        *out = (Decimal34){0};
        return D34_OK;
    }
    Digits remainder = {0}, divisor = {0};
    uint8_t result[D34_DIGITS + 1];
    for (unsigned i = 0; i < D34_DIGITS; ++i) {
        remainder[i] = a->digit[D34_DIGITS - i - 1];
        divisor[i] = b->digit[D34_DIGITS - i - 1];
    }
    int exponent = a->exponent - b->exponent;
    if (compare(remainder, divisor, SCRATCH_DIGITS) < 0) {
        append_digit(remainder, 0);
        --exponent;
    }
    for (unsigned i = sizeof(result); i--;) {
        result[i] = divide_digit(remainder, divisor);
        append_digit(remainder, 0);
    }
    return finish(out, result, sizeof(result), exponent - D34_DIGITS, a->negative != b->negative, precision);
}

static void square_trial(Digits trial, const Digits root, unsigned digit, unsigned count)
{
    unsigned carry = digit * digit;
    for (unsigned i = 0; i < count; ++i) {
        unsigned value = (i ? root[i - 1] * 2u * digit : 0) + carry;
        carry = divide_by_ten(value);
        trial[i] = value - 10 * carry;
    }
}

unsigned d34_sqrt(Decimal34 *out, const Decimal34 *a, D34Precision precision)
{
    if (!a->digit[0]) {
        *out = (Decimal34){0};
        return D34_OK;
    }
    if (a->negative)
        return D34_DOMAIN;
    Digits remainder = {0}, root = {0}, trial;
    bool odd = a->exponent % 2 != 0;
    int exponent = (a->exponent - odd) / 2;
    unsigned index = 0;
    if (!odd)
        append_digit(remainder, a->digit[index++]);
    for (unsigned i = 0; i <= D34_DIGITS; ++i) {
        if (i % 8 == 0)
            FC_PROGRESS();
        if (i || odd) {
            for (unsigned digit = 0; digit < 2; ++digit) {
                append_digit(remainder, index < D34_DIGITS ? a->digit[index] : 0);
                ++index;
            }
        }
        /* At step i the partial root holds i digits. Its trial product and
         * the shifted remainder each fit in i + 3 digits. */
        unsigned count = i + 3;
        unsigned next = 0, high = 10;
        while (next + 1 < high) {
            unsigned middle = (next + high) / 2;
            square_trial(trial, root, middle, count);
            if (compare(remainder, trial, count) >= 0)
                next = middle;
            else
                high = middle;
        }
        square_trial(trial, root, next, count);
        subtract(remainder, trial, count);
        append_digit(root, next);
    }
    return finish(out, root, D34_DIGITS + 1, exponent - D34_DIGITS, false, precision);
}

