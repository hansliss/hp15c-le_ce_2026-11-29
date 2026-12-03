/* Decimal fixed point for the complex-power slow path. An exponent below
 * 10^100 can consume 100 fractional places in either log-product. Retain
 * 252 places so phase cancellation is still resolved below calculator range.
 * Twelve integer limbs accommodate both products before range reduction. */
enum { CP_FRAC = 28, CP_SIZE = 40 };
#define CP_RADIX UINT32_C(1000000000)

typedef struct {
    uint32_t limb[CP_SIZE];
    int sign;
} PrecisePower;

static PrecisePower cp_integer(unsigned value)
{
    PrecisePower number = {{0}, value != 0};
    number.limb[CP_FRAC] = value;
    return number;
}

static unsigned cp_length(const PrecisePower *value)
{
    unsigned size = CP_SIZE;
    while (size && !value->limb[size - 1])
        --size;
    return size;
}

static int cp_compare(const PrecisePower *a, const PrecisePower *b)
{
    for (unsigned i = CP_SIZE; i--;) {
        if (a->limb[i] != b->limb[i])
            return a->limb[i] < b->limb[i] ? -1 : 1;
    }
    return 0;
}

static void cp_add(PrecisePower *a, const PrecisePower *b, int direction)
{
    int sign = b->sign * direction;
    if (!sign)
        return;
    if (!a->sign) {
        *a = *b;
        a->sign = sign;
        return;
    }
    if (a->sign == sign) {
        unsigned carry = 0;
        for (unsigned i = 0; i < CP_SIZE; ++i) {
            uint32_t sum = a->limb[i] + b->limb[i] + carry;
            carry = sum >= CP_RADIX;
            a->limb[i] = sum - carry * CP_RADIX;
        }
        return;
    }
    int order = cp_compare(a, b);
    int borrow = 0;
    for (unsigned i = 0; i < CP_SIZE; ++i) {
        int32_t diff = (int32_t)a->limb[i] - (int32_t)b->limb[i];
        diff = (order < 0 ? -diff : diff) - borrow;
        borrow = diff < 0;
        a->limb[i] = diff + borrow * (int32_t)CP_RADIX;
    }
    a->sign = order < 0 ? sign : order ? a->sign : 0;
}

static void cp_times_small(PrecisePower *a, unsigned factor)
{
    uint64_t carry = 0;
    for (unsigned i = 0; i < CP_SIZE; ++i) {
        uint64_t product = (uint64_t)a->limb[i] * factor + carry;
        a->limb[i] = product % CP_RADIX;
        carry = product / CP_RADIX;
    }
}

static void cp_divide_small(PrecisePower *a, unsigned divisor)
{
    uint64_t remainder = 0;
    for (unsigned i = cp_length(a); i--;) {
        uint64_t dividend = remainder * CP_RADIX + a->limb[i];
        a->limb[i] = dividend / divisor;
        remainder = dividend % divisor;
    }
    if (!cp_length(a))
        a->sign = 0;
}

static PrecisePower cp_decimal(Decimal value)
{
    PrecisePower out = {{0}, 0};
    if (!value.mantissa)
        return out;
    unsigned position = 9 * CP_FRAC + value.scale;
    unsigned index = position / 9;
    uint64_t digits = magnitude(value);
    for (unsigned i = 0; i < position % 9; ++i)
        digits *= 10;
    while (digits) {
        out.limb[index++] = digits % CP_RADIX;
        digits /= CP_RADIX;
    }
    out.sign = value.mantissa < 0 ? -1 : 1;
    return out;
}

static void cp_product(PrecisePower *out, const PrecisePower *a,
                       const PrecisePower *b)
{
    *out = (PrecisePower){{0}, 0};
    unsigned a_size = cp_length(a), b_size = cp_length(b);
    if (!a_size || !b_size)
        return;
    uint64_t carry = 0;
    unsigned columns = a_size + b_size;
    for (unsigned column = 0; column < columns && column < CP_FRAC + CP_SIZE; ++column) {
        unsigned begin = column >= b_size ? column - b_size + 1 : 0;
        unsigned end = column < a_size ? column + 1 : a_size;
        uint64_t accum = carry;
        carry = 0;
        /* Sixteen products fit into uint64_t before carrying to the next limb. */
        for (unsigned i = begin; i < end;) {
            unsigned stop = end - i > 16 ? i + 16 : end;
            for (; i < stop; ++i)
                accum += (uint64_t)a->limb[i] * b->limb[column - i];
            carry += accum / CP_RADIX;
            accum %= CP_RADIX;
        }
        if (column >= CP_FRAC)
            out->limb[column - CP_FRAC] = accum % CP_RADIX;
    }
    out->sign = cp_length(out) ? a->sign * b->sign : 0;
}

static PrecisePower cp_multiply(const PrecisePower *a, const PrecisePower *b)
{
    PrecisePower out;
    cp_product(&out, a, b);
    return out;
}

/* Quotient of two nonnegative magnitudes with numerator <= denominator. */
static void cp_ratio(PrecisePower *out, PrecisePower *numerator,
                     const PrecisePower *denominator)
{
    *out = (PrecisePower){{0}, 1};
    for (unsigned i = CP_FRAC + 1; i--;) {
        uint32_t digits = 0;
        unsigned places = i == CP_FRAC ? 1 : 9;
        for (unsigned j = 0; j < places; ++j) {
            unsigned digit = 0;
            while (cp_compare(numerator, denominator) >= 0) {
                cp_add(numerator, denominator, -1);
                ++digit;
            }
            digits = 10 * digits + digit;
            cp_times_small(numerator, 10);
        }
        out->limb[i] = digits;
        service_math_watchdog();
        if (!numerator->sign)
            break;
    }
    if (!cp_length(out))
        out->sign = 0;
}

/* Constants truncated to the fixed-point scale. */
static const PrecisePower cp_ln2 = {{
    734139525, 65155524, 681574932, 120475172, 497955239, 350115364,
    673471123, 38623891, 435190307, 570828371, 961930727, 751635075,
    557032670, 235758130, 733685520, 20570685, 542001481, 996418687,
    605863326, 969694715, 493393621, 120680009, 360255254, 75500134,
    458176568, 417232121, 559945309, 693147180,
}, 1};
static const PrecisePower cp_ln10 = {{
    543667474, 219886746, 222287698, 846163366, 377732628, 505308965,
    198528393, 894826233, 680843799, 208325554, 689482907, 369098781,
    756666287, 465082806, 633409525, 42286248, 341967784, 89598298,
    235997205, 677352480, 967572609, 33327900, 628772976, 601101488,
    684364207, 17991454, 994045684, 302585092, 2,
}, 1};
static const PrecisePower cp_half_pi = {{
    600954572, 391582635, 824116893, 723064237, 487832966, 982214405,
    477465190, 822311474, 260552779, 51350969, 558725142, 704064240,
    115862679, 304775291, 323546922, 256641153, 991074043, 671058533,
    314017412, 143104499, 153908203, 487472296, 687552910, 98584699,
    639751442, 231321691, 794896619, 570796326, 1,
}, 1};

static const PrecisePower cp_one = {{[CP_FRAC] = 1}, 1};

/* The same odd series gives atanh(t) and atan(t), with alternating
 * signs for atan. All callers reduce |t| to at most 1/2. */
static void cp_odd_series(PrecisePower *sum, PrecisePower *t, int alternating)
{
    *sum = *t;
    PrecisePower square, term;
    cp_product(&square, t, t);
    for (unsigned n = 3; t->sign; n += 2) {
        service_math_watchdog();
        cp_product(&term, t, &square);
        *t = term;
        cp_divide_small(&term, n);
        cp_add(sum, &term, alternating && (n & 2) ? -1 : 1);
    }
}

__attribute__((noinline))
static void cp_log(PrecisePower *log, const PrecisePower *value)
{
    PrecisePower top = *value, bottom = *value;
    cp_add(&top, &cp_one, -1);
    cp_add(&bottom, &cp_one, 1);
    cp_ratio(log, &top, &bottom);
    top = *log;
    cp_odd_series(log, &top, 0);
    cp_times_small(log, 2);
}

__attribute__((noinline))
static void cp_log_radius(PrecisePower *log, Decimal major, const PrecisePower *ratio)
{
    PrecisePower work = cp_decimal((Decimal){magnitude(major), -9});
    PrecisePower scratch = cp_integer(2);
    unsigned shift = 0;
    while (cp_compare(&work, &scratch) >= 0) {
        cp_divide_small(&work, 2);
        ++shift;
    }
    cp_log(log, &work);
    int decade = major.scale + 9;
    if (decade) {
        work = cp_ln10;
        cp_times_small(&work, decade < 0 ? -decade : decade);
        cp_add(log, &work, decade < 0 ? -1 : 1);
    }
    if (shift) {
        work = cp_ln2;
        cp_times_small(&work, shift);
        cp_add(log, &work, 1);
    }
    work = cp_multiply(ratio, ratio);
    scratch = cp_integer(1);
    cp_add(&work, &scratch, 1);
    cp_log(&scratch, &work);
    cp_divide_small(&scratch, 2);
    cp_add(log, &scratch, 1);
}

__attribute__((noinline))
static void cp_atan(PrecisePower *result, PrecisePower *ratio)
{
    PrecisePower top = cp_integer(1);
    cp_divide_small(&top, 2);
    if (cp_compare(ratio, &top) <= 0) {
        cp_odd_series(result, ratio, 1);
        return;
    }
    top = cp_integer(1);
    PrecisePower bottom = top;
    cp_add(&top, ratio, -1);
    cp_add(&bottom, ratio, 1);
    cp_ratio(ratio, &top, &bottom);
    *result = cp_half_pi;
    cp_divide_small(result, 2);
    cp_odd_series(&top, ratio, 1);
    cp_add(result, &top, -1);
}

/* Reduce in radix 10 so the quotient never needs to fit in a machine word. */
static unsigned cp_reduce(PrecisePower *phase, const PrecisePower *unit)
{
    unsigned quadrant = 0;
    int sign = phase->sign;
    phase->sign = !!sign;
    PrecisePower divisor = *unit;
    unsigned positions = 0;
    while (cp_compare(phase, &divisor) >= 0) {
        cp_times_small(&divisor, 10);
        ++positions;
    }
    while (positions--) {
        cp_divide_small(&divisor, 10);
        unsigned digit = 0;
        while (cp_compare(phase, &divisor) >= 0) {
            cp_add(phase, &divisor, -1);
            ++digit;
        }
        quadrant = (10 * quadrant + digit) & 3;
        service_math_watchdog();
    }
    PrecisePower complement = *unit;
    cp_add(&complement, phase, -1);
    if (cp_compare(phase, &complement) > 0) {
        *phase = complement;
        sign = -sign;
        ++quadrant;
    }
    phase->sign *= sign;
    /* The caller applies the original sign to the quadrant. */
    return quadrant & 3;
}

static PrecisePower cp_exp(PrecisePower exponent)
{
    /* Halve to |x| < 1/4, evaluate the series, then square ten times. */
    cp_divide_small(&exponent, 1024);
    PrecisePower sum = cp_integer(1), term = sum;
    for (unsigned n = 1; term.sign; ++n) {
        service_math_watchdog();
        term = cp_multiply(&term, &exponent);
        cp_divide_small(&term, n);
        cp_add(&sum, &term, 1);
    }
    for (unsigned i = 0; i < 10; ++i) {
        service_math_watchdog();
        sum = cp_multiply(&sum, &sum);
    }
    return sum;
}

static void cp_circular(PrecisePower *sum, const PrecisePower *angle, int sine)
{
    PrecisePower square = cp_multiply(angle, angle);
    *sum = sine ? *angle : cp_integer(1);
    PrecisePower term = *sum;
    for (unsigned n = 1 + sine; term.sign; n += 2) {
        service_math_watchdog();
        term = cp_multiply(&term, &square);
        cp_divide_small(&term, n * (n + 1));
        term.sign = -term.sign;
        cp_add(sum, &term, 1);
    }
}

static Decimal cp_round(const PrecisePower *value, int decade, uint32_t *error)
{
    unsigned size = cp_length(value);
    if (!size)
        return (Decimal){0, 0};
    uint64_t leading = value->limb[--size];
    int scale = 9 * ((int)size - CP_FRAC) + decade;
    while (leading < MIN_MANTISSA && size) {
        leading = leading * CP_RADIX + value->limb[--size];
        scale -= 9;
    }
    if (leading < MANTISSA_LIMIT && size) {
        leading = leading * 10 + value->limb[size - 1] / (CP_RADIX / 10);
        --scale;
    }
    return normalize(value->sign * (int64_t)leading, scale, error);
}

typedef struct {
    Decimal y, yi, x, xi;
    Decimal *real, *imag;
} PrecisePowerInputs;

enum { CP_ROUNDING = 1, CP_OVERFLOW_SIGN, CP_OVERFLOW_BOUNDARY, CP_UNDERFLOW_BOUNDARY };

/* A stable hook when the rounded estimate is used. Retained RAM still
 * holds the original packed operands at this point. */
__attribute__((noinline)) static void cp_note_estimate(unsigned reason)
{
#ifdef CP_ROUNDING_OBSERVER
    CP_ROUNDING_OBSERVER(reason);
#else
    __asm__ volatile("" : : "r"(reason) : "memory");
#endif
}

static int cp_exact_scale(Decimal value)
{
    while (value.mantissa && value.mantissa % 10 == 0) {
        value.mantissa /= 10;
        ++value.scale;
    }
    return value.scale;
}

/* Align the denominator before dividing. Truncating the quotient after
 * 252 places preserves the rounding digit throughout calculator range. */
static Decimal cp_round_quotient(PrecisePower *numerator, const PrecisePower *divisor,
                                 uint32_t *error)
{
    if (!numerator->sign)
        return (Decimal){0, 0};
    PrecisePower denominator = *divisor;
    int sign = numerator->sign;
    int decade = 0;
    numerator->sign = 1;
    while (cp_compare(numerator, &denominator) > 0) {
        cp_times_small(&denominator, 10);
        ++decade;
    }
    PrecisePower quotient;
    cp_ratio(&quotient, numerator, &denominator);
    quotient.sign *= sign;
    return cp_round(&quotient, decade, error);
}

enum { SMALL_POWER_LIMIT = 16 };

/* Accumulate a binomial term at its exact decimal scale. The coefficient
 * needs only a few limbs even when other terms lie hundreds of places away. */
static void cp_add_power_term(int32_t *limbs, int scale, Decimal a, Decimal b,
                              unsigned exponent, unsigned k, unsigned coefficient)
{
    uint32_t digits[(10 * SMALL_POWER_LIMIT + 3) / DECIMAL_LIMB_DIGITS + 2];
    unsigned size = 1;
    digits[0] = coefficient;
    for (unsigned power = 0; power < exponent; ++power) {
        uint64_t factor = magnitude(power < k ? b : a);
        if (!factor)
            return;
        uint64_t carry = 0;
        for (unsigned i = 0; i < size; ++i) {
            uint64_t product = digits[i] * factor + carry;
            digits[i] = product % DECIMAL_LIMB_BASE;
            carry = product / DECIMAL_LIMB_BASE;
        }
        while (carry) {
            digits[size++] = carry % DECIMAL_LIMB_BASE;
            carry /= DECIMAL_LIMB_BASE;
        }
    }
    int places = (int)(exponent - k) * a.scale + (int)k * b.scale - scale;
    unsigned index = places / DECIMAL_LIMB_DIGITS;
    int64_t factor = 1;
    for (int i = 0; i < places % DECIMAL_LIMB_DIGITS; ++i)
        factor *= 10;
    if (((k >> 1) ^ (a.mantissa < 0 ? exponent - k : 0) ^ (b.mantissa < 0 ? k : 0)) & 1)
        factor = -factor;
    int64_t carry = 0;
    for (unsigned i = 0; i < size || carry; ++i) {
        int64_t total = limbs[index + i] + carry;
        if (i < size)
            total += factor * digits[i];
        carry = total / (int64_t)DECIMAL_LIMB_BASE;
        limbs[index + i] = (int32_t)(total - carry * (int64_t)DECIMAL_LIMB_BASE);
    }
}

/* Carries are propagated as terms arrive, so even a wide exponent span
 * fits in signed 32-bit limbs. The highest nonzero limb gives the sign. */
static Decimal cp_round_power_limbs(int32_t *limbs, unsigned size, int scale,
                                     uint32_t *error)
{
    while (size && !limbs[size - 1])
        --size;
    if (!size)
        return (Decimal){0, 0};
    int sign = limbs[size - 1] < 0 ? -1 : 1;
    int32_t borrow = 0;
    for (unsigned i = 0; i < size; ++i) {
        int32_t digit = sign * limbs[i] - borrow;
        borrow = digit < 0;
        limbs[i] = digit + borrow * (int32_t)DECIMAL_LIMB_BASE;
    }
    while (size && !limbs[size - 1])
        --size;
    if (!size)
        return (Decimal){0, 0};
    uint64_t leading = limbs[--size];
    while (size && leading < MIN_MANTISSA)
        leading = leading * DECIMAL_LIMB_BASE + limbs[--size];
    scale += (int)size * DECIMAL_LIMB_DIGITS;
    if (size) {
        uint32_t place = DECIMAL_LIMB_BASE;
        while (place > 1 && leading < UINT64_C(10000000000000000)) {
            place /= 10;
            leading *= 10;
            --scale;
        }
        leading += (uint32_t)limbs[size - 1] / place;
    }
    return normalize(sign * (int64_t)leading, scale, error);
}

static Decimal cp_small_power_component(Decimal a, Decimal b, unsigned exponent,
                                         unsigned parity, uint32_t *error)
{
    int low = a.scale < b.scale ? a.scale : b.scale;
    int high = a.scale > b.scale ? a.scale : b.scale;
    int scale = (int)exponent * low;
    unsigned size = (exponent * (high - low) + 10 * exponent + 3) / DECIMAL_LIMB_DIGITS + 3;
    int32_t limbs[size];
    for (unsigned i = 0; i < size; ++i)
        limbs[i] = 0;
    unsigned coefficient = 1;
    for (unsigned k = 0; k <= exponent; ++k) {
        if ((k & 1) == parity) {
            service_math_watchdog();
            cp_add_power_term(limbs, scale, a, b, exponent, k, coefficient);
        }
        coefficient = coefficient * (exponent - k) / (k + 1);
    }
    return cp_round_power_limbs(limbs, size, scale, error);
}

/* Products are exact when their scale and magnitude fit in fixed point.
 * For negative powers invert the exact Cartesian result before rounding. */
__attribute__((noinline))
static int cp_fixed_integer_result(const PrecisePowerInputs *inputs, int exponent,
                                   int reciprocal, uint32_t *error)
{
    Decimal y = inputs->y, yi = inputs->yi;
    int y_scale = cp_exact_scale(y), yi_scale = cp_exact_scale(yi);
    int low = !yi.mantissa || (y.mantissa && y_scale < yi_scale) ? y_scale : yi_scale;
    int high = !yi.mantissa || (y.mantissa && y.scale > yi.scale) ? y.scale : yi.scale;
    int product_count = reciprocal ? 2 * exponent : exponent;
    int headroom = reciprocal ? 3 : 0;
    if (low * product_count < -9 * CP_FRAC ||
        (high + 11) * product_count + headroom >= 9 * (CP_SIZE - CP_FRAC))
        return 0;

    PrecisePower zr = cp_decimal(y), zi = cp_decimal(yi);
    PrecisePower r = zr, i = zi;
    for (int n = 1; n < exponent; ++n) {
        service_math_watchdog();
        PrecisePower real = cp_multiply(&r, &zr), imag = cp_multiply(&r, &zi);
        PrecisePower product = cp_multiply(&i, &zi);
        cp_add(&real, &product, -1);
        product = cp_multiply(&i, &zr);
        cp_add(&imag, &product, 1);
        r = real;
        i = imag;
    }
    *error = 0;
    if (reciprocal) {
        PrecisePower denominator = cp_multiply(&r, &r);
        PrecisePower square = cp_multiply(&i, &i);
        cp_add(&denominator, &square, 1);
        i.sign = -i.sign;
        *inputs->real = cp_round_quotient(&r, &denominator, error);
        *inputs->imag = cp_round_quotient(&i, &denominator, error);
    } else {
        *inputs->real = cp_round(&r, 0, error);
        *inputs->imag = cp_round(&i, 0, error);
    }
    return 1;
}

static int cp_integer_result(const PrecisePowerInputs *inputs, uint32_t *error)
{
    Decimal x = inputs->x, y = inputs->y, yi = inputs->yi;
    if (inputs->xi.mantissa || x.scale < -9 || x.scale > -8 || !x.mantissa)
        return 0;
    int64_t divisor = x.scale == -9 ? MIN_MANTISSA : MIN_MANTISSA / 10;
    if (x.mantissa % divisor)
        return 0;
    int exponent = magnitude(x) / divisor;
    if (exponent <= SMALL_POWER_LIMIT && x.mantissa > 0) {
        *error = 0;
        *inputs->real = cp_small_power_component(y, yi, exponent, 0, error);
        *inputs->imag = cp_small_power_component(y, yi, exponent, 1, error);
        return 1;
    }
    return cp_fixed_integer_result(inputs, exponent, x.mantissa < 0, error);
}

__attribute__((noinline))
static unsigned cp_finish_estimate(const PrecisePowerInputs *inputs, unsigned reason,
                                   uint32_t rounded_error)
{
    uint32_t exact_error;
    if (cp_integer_result(inputs, &exact_error))
        return exact_error;
    /* Keep the central estimate rounded by the normal decimal rules.
     * At extreme growth a nonzero estimate supplies the saturation sign. */
    cp_note_estimate(reason);
    return rounded_error;
}

/* Separate the large fixed-point work by lifetime. The base logarithm
 * and the final rounding bounds need separate call frames. */
typedef struct {
    PrecisePower growth, phase, uncertainty;
    unsigned quadrant;
    int exact_axis;
} PrecisePowerPolar;

static const PrecisePower cp_growth_limit = {{[CP_FRAC] = 231}, 1};

__attribute__((noinline))
static int cp_base_ratio(Decimal y, Decimal yi, PrecisePower *ratio, int *order)
{
    PrecisePower r = cp_decimal(y), i = cp_decimal(yi);
    r.sign = !!r.sign;
    i.sign = !!i.sign;
    *order = cp_compare(&r, &i);
    PrecisePower unit = cp_integer(1);
    int unit_radius = 0;
    if (cp_compare(*order >= 0 ? &r : &i, &unit) <= 0) {
        /* Input squares fit exactly at this scale. Preserve log(1) = 0
         * even if the logarithm series would leave a small residual. */
        PrecisePower square = cp_multiply(&r, &r), other = cp_multiply(&i, &i);
        cp_add(&square, &other, 1);
        unit_radius = cp_compare(&square, &unit) == 0;
    }
    cp_ratio(ratio, *order >= 0 ? &i : &r, *order >= 0 ? &r : &i);
    return unit_radius;
}

__attribute__((noinline))
static int cp_prepare(const PrecisePowerInputs *inputs, PrecisePowerPolar *polar,
                      int octant, int unit_radius)
{
    Decimal x = inputs->x, xi = inputs->xi;
    const PrecisePower *radius = &polar->uncertainty, *offset = &polar->phase;
    PrecisePower u = cp_decimal(x), v = cp_decimal(xi);
    PrecisePower work = *offset, term;
    if (octant) {
        term = cp_half_pi;
        cp_times_small(&term, octant < 0 ? -octant : octant);
        cp_divide_small(&term, 2);
        term.sign = octant < 0 ? -1 : 1;
        cp_add(&work, &term, 1);
    }

    cp_product(&polar->growth, &u, radius);
    cp_product(&term, &v, &work);
    cp_add(&polar->growth, &term, -1);
    *inputs->real = *inputs->imag = (Decimal){0, 0};
    if (polar->growth.sign < 0 && cp_compare(&polar->growth, &cp_growth_limit) > 0)
        return 0;

    /* Reduce the exact rational octant product before multiplying by pi. */
    PrecisePower phase;
    cp_product(&phase, &u, offset);
    cp_product(&term, &v, radius);
    cp_add(&phase, &term, 1);
    unsigned axis_quadrant = 0;
    if (octant) {
        work = u;
        cp_times_small(&work, octant < 0 ? -octant : octant);
        cp_divide_small(&work, 2);
        work.sign *= octant < 0 ? -1 : 1;
        axis_quadrant = (unsigned)(work.sign * (int)(work.limb[CP_FRAC] % 4));
        work.limb[CP_FRAC] = 0;
        for (unsigned limb = CP_FRAC + 1; limb < CP_SIZE; ++limb)
            work.limb[limb] = 0;
        cp_product(&term, &work, &cp_half_pi);
        cp_add(&phase, &term, 1);
    }
    polar->exact_axis = (!x.mantissa || !offset->sign) &&
                     (!xi.mantissa || unit_radius) && !phase.sign;
    int negative = phase.sign < 0;
    unsigned quadrant = cp_reduce(&phase, &cp_half_pi);
    if (negative)
        quadrant = -quadrant;
    polar->quadrant = quadrant + axis_quadrant;
    polar->phase = phase;

    PrecisePower unit_uncertainty = {{10000000}, 1}; /* 10^-245 */
    /* Keep seven guard digits for series truncation, the logarithm range
     * shifts and phase reduction. Scale that budget by the actual exponents. */
    u.sign = !!u.sign;
    v.sign = !!v.sign;
    cp_add(&u, &v, 1);
    work = cp_integer(1);
    cp_add(&u, &work, 1);
    cp_product(&polar->uncertainty, &u, &unit_uncertainty);
    return 1;
}

__attribute__((noinline))
static unsigned cp_render(const PrecisePowerInputs *inputs, PrecisePowerPolar *polar,
                          PrecisePower *cosine_component, uint32_t *error)
{
    unsigned odd = polar->quadrant & 1u;
    PrecisePower *sine = odd ? cosine_component : &polar->phase;
    PrecisePower *cosine = odd ? &polar->phase : cosine_component;
    if (odd)
        cosine->sign = -cosine->sign;
    if (polar->quadrant & 2u) {
        sine->sign = -sine->sign;
        cosine->sign = -cosine->sign;
    }

    enum { SATURATION_DECADE = 360, SATURATED_SCALE = 450 };
    int decade = 0;
    unsigned reason = 0;
    if (polar->growth.sign > 0) {
        /* A component smaller than the retained phase error cannot be
         * classified when multiplied by a sufficiently large magnitude. */
        if (cp_compare(&polar->growth, &cp_growth_limit) > 0) {
            PrecisePower decade_limit = cp_ln10;
            cp_times_small(&decade_limit, 18);
            while (cp_compare(&polar->growth, &decade_limit) > 0 && decade < SATURATION_DECADE) {
                cp_add(&polar->growth, &decade_limit, -1);
                decade += 18;
                service_math_watchdog();
            }
            if (decade == SATURATION_DECADE) {
                /* A component just above the error bound may still be
                 * small after subtraction. Require twice the error bound. */
                cp_times_small(&polar->uncertainty, 2);
                if (((!polar->exact_axis || sine->sign) && cp_compare(sine, &polar->uncertainty) < 0) ||
                    ((!polar->exact_axis || cosine->sign) && cp_compare(cosine, &polar->uncertainty) < 0))
                    reason = CP_OVERFLOW_SIGN;
                polar->growth = cp_integer(0);
                decade = SATURATED_SCALE;
            }
        }
    }
    PrecisePower factor = cp_exp(polar->growth);
    int real_uncertain = !polar->exact_axis || cosine->sign;
    int imag_uncertain = !polar->exact_axis || sine->sign;
    *cosine = cp_multiply(&factor, cosine);
    *sine = cp_multiply(&factor, sine);
    *error = 0;
    *inputs->real = cp_round(cosine, decade, error);
    *inputs->imag = cp_round(sine, decade, error);
    if (reason || decade == SATURATED_SCALE)
        return reason;

    PrecisePower margin = cp_multiply(&factor, &polar->uncertainty);
    cp_times_small(&margin, 4);
    PrecisePower floor = {{1000}, 1};
    cp_add(&margin, &floor, 1);
    for (int direction = -1; direction <= 1; direction += 2) {
        PrecisePower bound = *cosine;
        if (real_uncertain)
            cp_add(&bound, &margin, direction);
        uint32_t bound_error = 0;
        Decimal real_bound = cp_round(&bound, decade, &bound_error);
        bound = *sine;
        if (imag_uncertain)
            cp_add(&bound, &margin, direction);
        Decimal imag_bound = cp_round(&bound, decade, &bound_error);
        Decimal real = *inputs->real, imag = *inputs->imag;
        if (bound_error != *error)
            return CP_OVERFLOW_BOUNDARY;
        if ((real_bound.mantissa == 0) != (real.mantissa == 0) ||
            (imag_bound.mantissa == 0) != (imag.mantissa == 0))
            return CP_UNDERFLOW_BOUNDARY;
        if (real_bound.scale != real.scale || imag_bound.scale != imag.scale ||
            real_bound.mantissa != real.mantissa || imag_bound.mantissa != imag.mantissa)
            return CP_ROUNDING;
    }
    return 0;
}

__attribute__((noinline))
static unsigned cp_project(const PrecisePowerInputs *inputs, PrecisePowerPolar *polar,
                           uint32_t *error)
{
    PrecisePower cosine;
    cp_circular(&cosine, &polar->phase, 0);
    cp_circular(&polar->phase, &polar->phase, 1);
    return cp_render(inputs, polar, &cosine, error);
}

__attribute__((noinline))
static unsigned cp_evaluate(void *context)
{
    const PrecisePowerInputs *inputs = context;
    PrecisePowerPolar polar;
    int order;
    int unit_radius = cp_base_ratio(inputs->y, inputs->yi, &polar.growth, &order);
    if (unit_radius)
        polar.uncertainty = cp_integer(0);
    else
        cp_log_radius(&polar.uncertainty, order >= 0 ? inputs->y : inputs->yi, &polar.growth);
    cp_atan(&polar.phase, &polar.growth);
    int octant = 0;
    if (!order) {
        octant = 1;
        polar.phase = cp_integer(0);
    } else if (order < 0) {
        octant = 2;
        polar.phase.sign = -polar.phase.sign;
    }
    if (inputs->y.mantissa < 0) {
        octant = 4 - octant;
        polar.phase.sign = -polar.phase.sign;
    }
    if (inputs->yi.mantissa < 0) {
        octant = -octant;
        polar.phase.sign = -polar.phase.sign;
    }
    if (!cp_prepare(inputs, &polar, octant, unit_radius))
        return 0;
    uint32_t error;
    unsigned reason = cp_project(inputs, &polar, &error);
    return error | (reason << 8);
}

/* Let the polar frame unwind before attempting the exact integer fallback. */
static unsigned cp_evaluate_with_fallback(void *context)
{
    unsigned result = cp_evaluate(context);
    unsigned reason = result >> 8, error = result & 0xffu;
    return reason ? cp_finish_estimate(context, reason, error) : error;
}

#ifdef MATRIX_KEYPAD_PROBE
#include <stddef.h>
void *memcpy(void *destination, const void *source, size_t length)
{
    volatile uint8_t *out = destination;
    const uint8_t *in = source;
    for (size_t i = 0; i < length; ++i)
        out[i] = in[i];
    return destination;
}

void *memset(void *destination, int value, size_t length)
{
    volatile uint8_t *out = destination;
    for (size_t i = 0; i < length; ++i)
        out[i] = value;
    return destination;
}
#endif

#ifdef LE_RENODE_ONLY
/* The freestanding image has no C library for Clang's structure copies. */
void __aeabi_memcpy4(void *destination, const void *source, unsigned length)
{
    volatile uint8_t *out = destination;
    const uint8_t *in = source;
    for (unsigned i = 0; i < length; ++i)
        out[i] = in[i];
}

/* Clang also emits the unaligned entry point for some aggregate copies. */
void __aeabi_memcpy(void *destination, const void *source, unsigned length)
    __attribute__((alias("__aeabi_memcpy4")));

void __aeabi_memclr4(void *destination, unsigned length)
{
    volatile uint8_t *out = destination;
    for (unsigned i = 0; i < length; ++i)
        out[i] = 0;
}

/* The stock supervisor stack is shared with the interpreter and cannot
 * hold the larger arithmetic temporaries. Only Renode maps this stack.
 * Interrupt mode keeps its own stack throughout the call. */
__asm__(
    ".pushsection .text.le_native_work_on_stack, \"ax\"\n"
    ".arm\n"
    ".global le_native_work_on_stack\n"
    ".type le_native_work_on_stack, %function\n"
    "le_native_work_on_stack:\n"
    "  push {r4, lr}\n"
    "  mov r4, sp\n"
    "  ldr sp, =0x214000\n"
    "  mov ip, r0\n"
    "  mov r0, r1\n"
    "  mov lr, pc\n"
    "  bx ip\n"
    "  mov sp, r4\n"
    "  pop {r4, lr}\n"
    "  bx lr\n"
    "  .ltorg\n"
    ".popsection\n");
#endif

static unsigned complex_power_precise(Decimal y, Decimal yi, Decimal x, Decimal xi,
                                      Decimal *real, Decimal *imag)
{
#ifdef FEASIBILITY_BOARD
    uintptr_t stack;
    __asm__ volatile("mov %0, sp" : "=r"(stack));
    /* The polar and integer retries use distinct stack lifetimes. Allow
     * 2,352 bytes for the deepest retry and keep 128 bytes at the SRAM base. */
    if (stack < UINT32_C(0x200000) + 128 + 2352)
        return CALCULATOR_WORKSPACE_ERROR;
#endif
    PrecisePowerInputs inputs = {y, yi, x, xi, real, imag};
#ifdef LE_RENODE_ONLY
    return le_native_work_on_stack(cp_evaluate_with_fallback, &inputs);
#else
    return cp_evaluate_with_fallback(&inputs);
#endif
}

#undef CP_RADIX
