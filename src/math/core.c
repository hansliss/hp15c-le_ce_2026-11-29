#include "core.h"
#include "progress.h"
#ifdef LE_NATIVE_MATH_PROBE
#include "le_nut_flow.h"
#endif

static inline void service_math_watchdog(void)
{
    FC_PROGRESS();
#ifdef LE_NATIVE_MATH_PROBE
    *(volatile uint32_t *)(uintptr_t)LE_NUT_WATCHDOG_ADDRESS = LE_NUT_WATCHDOG_RESTART;
#endif
}

#define MIN_MANTISSA UINT64_C(1000000000)
#define MANTISSA_LIMIT UINT64_C(10000000000)
#define MIN_SCALE (-108)
#define MAX_SCALE 90

static Decimal normalize(int64_t value, int scale, uint32_t *error)
{
    int negative = value < 0;
    uint64_t magnitude = negative ? -value : value;
    unsigned rounding_digit = 0;

    if (!magnitude)
        return (Decimal){0, 0};
    while (magnitude >= MANTISSA_LIMIT) {
        rounding_digit = magnitude % 10;
        magnitude /= 10;
        ++scale;
    }
    while (magnitude < MIN_MANTISSA) {
        magnitude *= 10;
        --scale;
    }
    if (rounding_digit >= 5)
        ++magnitude;
    if (magnitude == MANTISSA_LIMIT) {
        magnitude /= 10;
        ++scale;
    }
    if (scale < MIN_SCALE)
        return (Decimal){0, 0};
    if (scale > MAX_SCALE) {
        *error = 1;
        magnitude = MANTISSA_LIMIT - 1;
        scale = MAX_SCALE;
    }
    return (Decimal){negative ? -(int64_t)magnitude : (int64_t)magnitude, scale};
}

Decimal decimal_round(Decimal value, int scale, uint32_t *error)
{
    if (!value.mantissa || scale <= value.scale)
        return value;
    if (scale - value.scale > 10)
        return (Decimal){0, 0};
    int sign = value.mantissa < 0 ? -1 : 1;
    unsigned rounding_digit = 0;
    while (value.scale < scale) {
        int digit = value.mantissa % 10;
        rounding_digit = digit < 0 ? -digit : digit;
        value.mantissa /= 10;
        ++value.scale;
    }
    return normalize(value.mantissa + (rounding_digit >= 5 ? sign : 0), scale, error);
}

Decimal decimal_from_scaled_integer(int64_t value, int scale, uint32_t *error)
{
    return normalize(value, scale, error);
}

Decimal decimal_add(Decimal a, Decimal b, uint32_t *error)
{
    if (!a.mantissa)
        return b;
    if (!b.mantissa)
        return a;
    if (a.scale < b.scale) {
        Decimal swap = a;
        a = b;
        b = swap;
    }
    int gap = a.scale - b.scale;
    if (gap > 11)
        return a;
    /* Eight guard places leave room for both aligned mantissas. */
    int places = gap > 8 ? 8 : gap;
    for (int i = 0; i < places; ++i)
        a.mantissa *= 10;
    /* Floor the magnitude when a discarded tail opposes it. */
    int tail = 0;
    for (int i = places; i < gap; ++i) {
        tail |= b.mantissa % 10 != 0;
        b.mantissa /= 10;
    }
    int64_t sum = a.mantissa + b.mantissa;
    if (tail) {
        if (sum > 0 && b.mantissa < 0)
            --sum;
        if (sum < 0 && b.mantissa > 0)
            ++sum;
    }
    return normalize(sum, a.scale - places, error);
}

static uint64_t magnitude(Decimal value)
{
    return value.mantissa < 0 ? -value.mantissa : value.mantissa;
}

static int64_t with_sign(uint64_t value, Decimal a, Decimal b)
{
    return (a.mantissa < 0) != (b.mantissa < 0) ? -(int64_t)value
                                               : (int64_t)value;
}

Decimal decimal_multiply(Decimal a, Decimal b, uint32_t *error)
{
    const uint64_t base = UINT64_C(100000);
    uint64_t left = magnitude(a);
    uint64_t right = magnitude(b);
    /* Keep the upper fifteen product digits. A nonzero product has at
       least nineteen digits, so these include its rounding digit. */
    uint64_t high = (left / base) * right +
                    (left % base) * (right / base) +
                    ((left % base) * (right % base)) / base;
    return normalize(with_sign(high, a, b), a.scale + b.scale + 5, error);
}

/* Nut matrix arithmetic carries a 13-digit working mantissa. Keep the
 * exponent separate so intermediate products can exceed the stored range. */
static Decimal lu_working(Decimal value)
{
    while (magnitude(value) >= UINT64_C(10000000000000)) {
        value.mantissa /= 10;
        ++value.scale;
    }
    while (value.mantissa && magnitude(value) < UINT64_C(1000000000000)) {
        value.mantissa *= 10;
        --value.scale;
    }
    return value;
}

Decimal decimal_lu_product(Decimal a, Decimal b)
{
    if (!a.mantissa || !b.mantissa)
        return (Decimal){0, 0};
    a = lu_working(a);
    uint64_t left = magnitude(a), right = magnitude(b);
    /* b is a ten-digit stored factor. Both partial products fit in 64 bits. */
    uint64_t product = (left / MIN_MANTISSA) * right +
                       ((left % MIN_MANTISSA) * right) / MIN_MANTISSA;
    return lu_working((Decimal){with_sign(product, a, b), a.scale + b.scale + 9});
}

Decimal decimal_lu_subtract(Decimal entry, Decimal product)
{
    if (!product.mantissa)
        return entry;
    if (!entry.mantissa)
        return (Decimal){-product.mantissa, product.scale};

    entry = lu_working(entry);
    product = lu_working(product);
    int gap = entry.scale - product.scale;
    if (gap >= 13)
        return entry;
    if (gap <= -13)
        return (Decimal){-product.mantissa, product.scale};
    for (; entry.scale < product.scale; ++entry.scale)
        entry.mantissa /= 10;
    for (; product.scale < entry.scale; ++product.scale)
        product.mantissa /= 10;
    return lu_working((Decimal){entry.mantissa - product.mantissa, entry.scale});
}

Decimal decimal_lu_store(Decimal value, uint32_t *error)
{
    return normalize(value.mantissa, value.scale, error);
}

static Decimal divide_scaled(Decimal a, Decimal b, uint64_t radix, int places,
                             uint32_t *error)
{
    if (!a.mantissa)
        return a;
    uint64_t numerator = magnitude(a) * radix;
    uint64_t denominator = magnitude(b);
    uint64_t quotient = numerator / denominator;
    uint64_t remainder = numerator % denominator;
    int scale = a.scale - b.scale - places;
    if (quotient < MIN_MANTISSA) {
        remainder *= 10;
        quotient = quotient * 10 + remainder / denominator;
        remainder %= denominator;
        --scale;
    }
    if (remainder * 2 >= denominator)
        ++quotient;
    return normalize(with_sign(quotient, a, b), scale, error);
}

Decimal decimal_divide(Decimal a, Decimal b, uint32_t *error)
{
    return divide_scaled(a, b, MIN_MANTISSA, 9, error);
}

Decimal decimal_lu_divide(Decimal a, Decimal b, uint32_t *error)
{
    return divide_scaled(lu_working(a), b, UINT64_C(1000000), 6, error);
}

static Decimal square_root(Decimal x)
{
    if (!x.mantissa)
        return x;
    uint64_t radicand = x.mantissa;
    int scale = x.scale;
    if (scale % 2) {
        radicand *= 10;
        --scale;
    }
    uint64_t place = 1;
    while (radicand / place >= 100)
        place *= 100;
    uint64_t root = 0;
    uint64_t remainder = 0;
    for (unsigned i = 0; i < 10; ++i) {
        remainder *= 100;
        if (place) {
            remainder += radicand / place % 100;
            place /= 100;
        } else {
            scale -= 2;
        }
        unsigned digit = 9;
        while ((20 * root + digit) * digit > remainder)
            --digit;
        remainder -= (20 * root + digit) * digit;
        root = 10 * root + digit;
    }
    if (remainder > root)
        ++root;
    if (root == MANTISSA_LIMIT) {
        root /= 10;
        scale += 2;
    }
    return (Decimal){root, scale / 2};
}

static Decimal log_near_one(int64_t difference, uint64_t divisor,
                            uint32_t *error)
{
    if (!difference)
        return (Decimal){0, 0};
    int negative = difference < 0;
    uint64_t distance = negative ? -difference : difference;
    uint64_t leading = distance;
    int scale = divisor == MIN_MANTISSA ? -9 : -10;
    while (leading < MIN_MANTISSA) {
        leading *= 10;
        --scale;
    }
    if (!negative && leading == MIN_MANTISSA) {
        /* ln(1+t) is smaller than t, so use the preceding decade. */
        leading *= 10;
        --scale;
    }

    /* Round the small correction separately from the exactly scaled linear
       term. Adding them in binary64 can erase which side of a tie we are on. */
    double ratio = (double)distance / (double)divisor;
    double direction = negative ? ratio : -ratio;
    double series = 1.0 / 7.0;
    for (unsigned term = 6; term >= 2; --term)
        series = 1.0 / term + direction * series;
    int64_t correction = (int64_t)((double)leading * ratio * series + 0.5);
    return normalize(negative ? -(int64_t)leading - correction
                              : (int64_t)leading - correction, scale, error);
}

static const double ln_10 = 2.30258509299404568402;
static const Decimal one = {MIN_MANTISSA, -9};

static int split_log(Decimal x, uint64_t *divisor)
{
    int decade = x.scale + 9;
    *divisor = MIN_MANTISSA;
    if (x.mantissa >= INT64_C(3162277660)) {
        *divisor = MANTISSA_LIMIT;
        ++decade;
    }
    return decade;
}

static double log_ratio(double z)
{
    /* ln(m) = 2 atanh((m-1)/(m+1)). */
    double z2 = z * z;
    double series = 0;
    for (unsigned term = 63; term > 1; term -= 2)
        series = 1.0 / term + z2 * series;
    return 2.0 * z * (1.0 + z2 * series);
}

static double log_mantissa(Decimal x, uint64_t divisor)
{
    return log_ratio((double)(x.mantissa - (int64_t)divisor) /
                     (double)(x.mantissa + (int64_t)divisor));
}

static double decimal_power10(int scale)
{
    double result = 1.0;
    double power = scale < 0 ? 0.1 : 10.0;
    unsigned places = scale < 0 ? -scale : scale;
    while (places) {
        if (places & 1)
            result *= power;
        places >>= 1;
        if (places)
            power *= power;
    }
    return result;
}

double decimal_to_working(Decimal x)
{
    return (double)x.mantissa * decimal_power10(x.scale);
}

Decimal decimal_from_working(double value, int scale, uint32_t *error)
{
    if (value == 0.0)
        return (Decimal){0, 0};
    int negative = value < 0;
    if (negative)
        value = -value;
    while (value >= MANTISSA_LIMIT) {
        if (!(scale & 7))
            service_math_watchdog();
        value /= 10.0;
        ++scale;
    }
    while (value < MIN_MANTISSA) {
        if (!(scale & 7))
            service_math_watchdog();
        value *= 10.0;
        --scale;
    }
    int64_t mantissa = (int64_t)(value + 0.5);
    return normalize(negative ? -mantissa : mantissa, scale, error);
}

static Decimal logarithm(Decimal x, unsigned key, uint32_t *error)
{
    uint64_t divisor;
    int decade = split_log(x, &divisor);
    int64_t difference = x.mantissa - (int64_t)divisor;
    if (key == LN && decade == 0 && difference >= -100000 && difference <= 100000)
        return log_near_one(difference, divisor, error);

    double reduced = log_mantissa(x, divisor);
    return decimal_from_working(key == LOG ? decade + reduced / ln_10
                                   : decade * ln_10 + reduced, 0, error);
}

static double exp_series(double residual)
{
    double series = 1.0;
    for (unsigned term = 20; term > 1; --term)
        series = 1.0 + residual * series / term;
    return residual * series;
}

static double exp_reduced(double value, int *decade)
{
    double decades = value / ln_10;
    *decade = (int)(decades + (decades < 0 ? -0.5 : 0.5));
    /* Split ln(10) so subtracting an integral multiple leaves a small residual. */
    double residual = (value - *decade * 2.30258509283876419067) -
                      *decade * 0.00000000015528149334448791;
    return exp_series(residual);
}

/* Round a small correction on the decimal grid on its side of one. */
static Decimal round_near_one(double correction, uint32_t *error)
{
    if (correction >= 0)
        return normalize(MIN_MANTISSA +
                         (int64_t)(correction * MIN_MANTISSA + 0.5), -9, error);
    return normalize(MANTISSA_LIMIT -
                     (int64_t)(-correction * MANTISSA_LIMIT + 0.5), -10, error);
}

static Decimal exponential(double value, uint32_t *error)
{
    /* Leave room for rounding at both limits of the stored decimal range. */
    if (value < -100.0 * ln_10)
        return (Decimal){0, 0};
    if (value > 100.0 * ln_10)
        return normalize(MIN_MANTISSA, MAX_SCALE + 1, error);

    int decade;
    double correction = exp_reduced(value, &decade);
    if (decade == 0 && correction > -0.01 && correction < 0.01)
        return round_near_one(correction, error);
    return decimal_from_working(1.0 + correction, decade, error);
}

/* Return -1 for fractional, 0 for even and 1 for odd. */
static int integer_parity(Decimal x)
{
    uint64_t value = magnitude(x);
    if (x.scale > 0 || !value)
        return 0;
    if (x.scale < -9)
        return -1;
    for (int scale = x.scale; scale < 0; ++scale) {
        if (value % 10)
            return -1;
        value /= 10;
    }
    return value & 1;
}

static Decimal ten_to_power(Decimal x, uint32_t *error)
{
    double value = decimal_to_working(x);
    if (integer_parity(x) >= 0 && value >= -100.5 && value <= 100.5) {
        int exponent = (int)(value + (value < 0 ? -0.5 : 0.5));
        return normalize(MIN_MANTISSA, exponent - 9, error);
    }
    return exponential(value * ln_10, error);
}

#define INTEGER_POWER_LIMIT 64
#define DECIMAL_LIMB_DIGITS 8
#define DECIMAL_LIMB_BASE UINT64_C(100000000)
#define POWER_LIMBS ((10 * INTEGER_POWER_LIMIT + DECIMAL_LIMB_DIGITS - 1) / DECIMAL_LIMB_DIGITS)

static int compare_power_product(const uint32_t *limbs, unsigned size,
                                 uint64_t multiplier, unsigned target_power)
{
    unsigned target_index = target_power / DECIMAL_LIMB_DIGITS;
    uint64_t digit = 2;
    for (unsigned i = 0; i < target_power % DECIMAL_LIMB_DIGITS; ++i)
        digit *= 10;
    int comparison = 0;
    uint64_t carry = 0;
    for (unsigned i = 0; i < size || carry || i <= target_index; ++i) {
        uint64_t product = carry;
        if (i < size)
            product += limbs[i] * multiplier;
        carry = product / DECIMAL_LIMB_BASE;
        uint64_t limb = product % DECIMAL_LIMB_BASE;
        uint64_t target = i == target_index ? digit : 0;
        if (limb != target)
            comparison = limb < target ? -1 : 1;
    }
    return comparison;
}

static Decimal integer_power(Decimal base, int exponent, uint32_t *error)
{
    if (exponent == 1)
        return base;
    if (exponent == 2)
        return decimal_multiply(base, base, error);
    if (exponent == -1)
        return decimal_divide(one, base, error);

    /* Multiplication by the ten-digit base is exact in base-10^8 limbs.
       Keeping all digits also lets reciprocal powers resolve exact ties. */
    uint32_t limbs[POWER_LIMBS];
    limbs[0] = 1;
    unsigned size = 1;
    unsigned count = exponent < 0 ? -exponent : exponent;
    uint64_t factor = magnitude(base);
    for (unsigned i = 0; i < count; ++i) {
        uint64_t carry = 0;
        for (unsigned limb = 0; limb < size; ++limb) {
            uint64_t product = limbs[limb] * factor + carry;
            limbs[limb] = product % DECIMAL_LIMB_BASE;
            carry = product / DECIMAL_LIMB_BASE;
        }
        while (carry) {
            limbs[size++] = carry % DECIMAL_LIMB_BASE;
            carry /= DECIMAL_LIMB_BASE;
        }
    }

    unsigned remaining = size - 1;
    uint64_t result = limbs[remaining];
    while (result < MANTISSA_LIMIT && remaining)
        result = result * DECIMAL_LIMB_BASE + limbs[--remaining];
    int scale = base.scale * (int)count + DECIMAL_LIMB_DIGITS * (int)remaining;
    if (exponent < 0) {
        unsigned places = 9;
        for (uint64_t digits = result; digits; digits /= 10)
            ++places;
        uint64_t estimate = (uint64_t)(decimal_power10(places) / (double)result + 0.5);
        unsigned target = places + DECIMAL_LIMB_DIGITS * remaining;
        if (compare_power_product(limbs, size, 2 * estimate - 1, target) > 0)
            --estimate;
        else if (compare_power_product(limbs, size, 2 * estimate + 1, target) <= 0)
            ++estimate;
        result = estimate;
        scale = -scale - (int)places;
    }
    int negative = base.mantissa < 0 && count % 2;
    return normalize(negative ? -(int64_t)result : (int64_t)result, scale, error);
}

static Decimal power(Decimal base, Decimal exponent, uint32_t *error)
{
    if (!exponent.mantissa)
        return one;
    if (!base.mantissa)
        return base;
    if (exponent.mantissa == INT64_C(5000000000) && exponent.scale == -10)
        return square_root(base);
    int parity = integer_parity(exponent);
    double value = decimal_to_working(exponent);
    if (parity >= 0 && value >= -INTEGER_POWER_LIMIT - 0.5 &&
        value <= INTEGER_POWER_LIMIT + 0.5)
        return integer_power(base, (int)(value + (value < 0 ? -0.5 : 0.5)), error);

    int negative = base.mantissa < 0 && parity == 1;
    base.mantissa = magnitude(base);
    uint64_t divisor;
    int decade = split_log(base, &divisor);
    Decimal result = exponential(value * (decade * ln_10 + log_mantissa(base, divisor)), error);
    if (negative)
        result.mantissa = -result.mantissa;
    return result;
}

static Decimal divide_limbs(const uint32_t *limbs, unsigned size, Decimal denominator,
                            int scale, int negative, uint32_t *error)
{
    uint64_t divisor = magnitude(denominator);
    uint64_t quotient = 0;
    uint64_t remainder = 0;
    while (size && quotient < MANTISSA_LIMIT) {
        uint64_t dividend = remainder * DECIMAL_LIMB_BASE + limbs[--size];
        quotient = quotient * DECIMAL_LIMB_BASE + dividend / divisor;
        remainder = dividend % divisor;
    }
    scale += DECIMAL_LIMB_DIGITS * (int)size;
    while (quotient < MIN_MANTISSA && remainder) {
        remainder *= 10;
        quotient = quotient * 10 + remainder / divisor;
        remainder %= divisor;
        --scale;
    }
    if (quotient < MANTISSA_LIMIT && remainder * 2 >= divisor)
        ++quotient;
    return normalize(negative ? -(int64_t)quotient : (int64_t)quotient, scale, error);
}

static Decimal delta_percent(Decimal x, Decimal y, uint32_t *error)
{
    if (!x.mantissa)
        return (Decimal){-(int64_t)MIN_MANTISSA, -7};

    int gap = x.scale - y.scale;
    int64_t major = x.mantissa;
    int64_t minor = -y.mantissa;
    if (gap < 0 || (!gap && magnitude(x) < magnitude(y))) {
        major = -y.mantissa;
        minor = x.mantissa;
    }
    unsigned shift = gap < 0 ? -gap : gap;
    int scale = gap < 0 ? gap + 2 : 2;
    int negative = major < 0;
    uint64_t coefficient = negative ? -major : major;

    /* Align and subtract exactly, including when subtracting 100 could
       move a seemingly negligible last digit across a rounding midpoint. */
    uint32_t limbs[(MAX_SCALE - MIN_SCALE + 10) / DECIMAL_LIMB_DIGITS + 1];
    unsigned size = shift / DECIMAL_LIMB_DIGITS;
    for (unsigned i = 0; i < size; ++i)
        limbs[i] = 0;
    for (unsigned i = 0; i < shift % DECIMAL_LIMB_DIGITS; ++i)
        coefficient *= 10;
    while (coefficient) {
        limbs[size++] = coefficient % DECIMAL_LIMB_BASE;
        coefficient /= DECIMAL_LIMB_BASE;
    }
    const int64_t radix = DECIMAL_LIMB_BASE;
    int64_t carry = negative ? -minor : minor;
    for (unsigned i = 0; carry && i < size; ++i) {
        int64_t value = limbs[i] + carry;
        int64_t digit = value % radix;
        if (digit < 0)
            digit += radix;
        limbs[i] = digit;
        carry = (value - digit) / radix;
    }
    if (carry)
        limbs[size++] = carry;
    return divide_limbs(limbs, size, y, scale, negative != (y.mantissa < 0), error);
}

static const double half_pi = 1.57079632679489661923;

#define RADIAN_LIMBS 16

/* floor((pi/2) * 10^120), in little-endian base-10^8 limbs. Keeping
   120 fractional places gives at least 20 places after reducing 10^100. */
static const uint32_t radian_quadrant[RADIAN_LIMBS] = {
    41153323, 40432566, 53399107, 12671058, 93140174, 14310449,
    53908203, 74722961, 55291048, 84699687, 14420985, 69163975,
    19231321, 67948966, 57079632, 1,
};

/* floor((pi/(2 ln(10))) * 10^120), for the phase of 10^z. */
static const uint32_t base10_quadrant[RADIAN_LIMBS] = {
    26168992, 32269177, 36367080, 71030238, 26334674, 68013108,
    97961408, 4273659, 96269995, 63741861, 78851050, 81271567,
    73742891, 69209206, 68218817, 0,
};

static int compare_angle(const uint32_t *left, const uint32_t *right)
{
    for (int i = RADIAN_LIMBS - 1; i >= 0; --i)
        if (left[i] != right[i])
            return left[i] > right[i] ? 1 : -1;
    return 0;
}

static void subtract_angle(uint32_t *result, const uint32_t *left, const uint32_t *right)
{
    int32_t borrow = 0;
    for (unsigned i = 0; i < RADIAN_LIMBS; ++i) {
        int32_t digit = (int32_t)left[i] - (int32_t)right[i] - borrow;
        borrow = digit < 0;
        result[i] = borrow ? digit + (int32_t)DECIMAL_LIMB_BASE : digit;
    }
}

static double angle_value(const uint32_t *limbs)
{
    double value = 0;
    for (int i = RADIAN_LIMBS - 1; i >= 0; --i)
        value = value * DECIMAL_LIMB_BASE + limbs[i];
    return value * 1e-120;
}

static double reduce_phase_multiple(Decimal x, unsigned *quadrant, int base10,
                                    unsigned multiplier)
{
    double radians_per_unit = base10 ? ln_10 : 1;
    if (x.scale < (base10 ? -10 : -9)) {
        double small = decimal_to_working(x) * multiplier * radians_per_unit;
        if (small <= half_pi / 2)
            return small;
    }
    const uint32_t *unit = base10 ? base10_quadrant : radian_quadrant;
    uint32_t remainder[RADIAN_LIMBS];
    for (unsigned i = 0; i < RADIAN_LIMBS; ++i)
        remainder[i] = 0;
    uint64_t place = MIN_MANTISSA;
    uint64_t value = (uint64_t)x.mantissa * multiplier;
    int digits = 130 + x.scale;
    while (value / place >= 10) {
        place *= 10;
        ++digits;
    }
    for (; digits > 0; --digits) {
        if (!(digits & 7))
            service_math_watchdog();
        uint32_t carry = place ? value / place % 10 : 0;
        place /= 10;
        for (unsigned i = 0; i < RADIAN_LIMBS; ++i) {
            uint32_t limb = 10 * remainder[i] + carry;
            carry = limb / DECIMAL_LIMB_BASE;
            remainder[i] = limb % DECIMAL_LIMB_BASE;
        }
        unsigned digit = 0;
        while (compare_angle(remainder, unit) >= 0) {
            subtract_angle(remainder, remainder, unit);
            ++digit;
        }
        *quadrant = (10 * *quadrant + digit) % 4;
    }
    double reduced = angle_value(remainder) * radians_per_unit;
    if (reduced <= half_pi / 2)
        return reduced;
    /* Reflect before converting the small distance from the pole to binary64. */
    subtract_angle(remainder, unit, remainder);
    *quadrant = (*quadrant + 1) % 4;
    return -angle_value(remainder) * radians_per_unit;
}

static double reduce_phase(Decimal x, unsigned *quadrant, int base10)
{
    return reduce_phase_multiple(x, quadrant, base10, 1);
}

static double reduce_angle(Decimal x, unsigned mode, unsigned *quadrant)
{
    if (mode == RAD)
        return reduce_phase(x, quadrant, 0);
    unsigned quarter = mode == GRAD ? 100 : 90;
    /* Decimal reduction is exact in degree and grad modes. */
    if (x.scale < -8)
        return decimal_to_working(x) * (half_pi / quarter);
    uint64_t unit = quarter;
    uint64_t value = x.mantissa;
    for (int i = x.scale; i < 0; ++i)
        unit *= 10;
    value %= 4 * unit;
    for (int i = 0; i < x.scale; ++i)
        value = value * 10 % (4 * unit);
    uint64_t remainder = value % unit;
    *quadrant = value / unit;
    if (2 * remainder > unit) {
        *quadrant = (*quadrant + 1) % 4;
        return -(double)(unit - remainder) / unit * half_pi;
    }
    return (double)remainder / unit * half_pi;
}

static void circular_series(double reduced, double *sine, double *cos_change)
{
    double squared = reduced * reduced;
    double sin_term = reduced;
    double cos_term = 1;
    *sine = sin_term;
    *cos_change = 0;
    for (unsigned i = 2; i <= 20; i += 2) {
        sin_term *= -squared / (i * (i + 1));
        cos_term *= -squared / (i * (i - 1));
        *sine += sin_term;
        *cos_change += cos_term;
    }
}

static void rotate_circular(unsigned quadrant, int negative, double *sine, double *cosine)
{
    if (quadrant & 1) {
        double swap = *sine;
        *sine = *cosine;
        *cosine = -swap;
    }
    if (quadrant & 2) {
        *sine = -*sine;
        *cosine = -*cosine;
    }
    if (negative)
        *sine = -*sine;
}

static Decimal circular(Decimal x, unsigned mode, unsigned key, uint32_t *error)
{
    unsigned quadrant = 0;
    int negative = x.mantissa < 0;
    x.mantissa = magnitude(x);
    double reduced = reduce_angle(x, mode, &quadrant);
    double sine, cos_change;
    circular_series(reduced, &sine, &cos_change);
    if (cos_change > -0.01 &&
        ((key == SIN && (quadrant & 1)) || (key == COS && !(quadrant & 1)))) {
        Decimal value = round_near_one(cos_change, error);
        if (((quadrant & 2) != 0) != (key == SIN && negative))
            value.mantissa = -value.mantissa;
        return value;
    }
    double cosine = 1 + cos_change;
    rotate_circular(quadrant, negative, &sine, &cosine);
    if (key == SIN)
        return decimal_from_working(sine, 0, error);
    if (key == COS)
        return decimal_from_working(cosine, 0, error);
    if (cosine == 0)
        return normalize(MIN_MANTISSA, MAX_SCALE + 1, error);
    return decimal_from_working(sine / cosine, 0, error);
}

double decimal_working_sqrt(double value)
{
    if (!value)
        return 0;
    double scale = 1;
    while (value < 1) {
        value *= 4;
        scale *= 0.5;
    }
    while (value > 4) {
        value *= 0.25;
        scale *= 2;
    }
    double root = 2;
    for (unsigned i = 0; i < 6; ++i)
        root = (root + value / root) * 0.5;
    return root * scale;
}

static double atan_working(double value)
{
    int reciprocal = value > 1;
    if (reciprocal)
        value = 1 / value;
    int diagonal = value > 0.41421356237309504880;
    if (diagonal)
        value = (value - 1) / (value + 1);
    double ratio = -value * value;
    double series = 0;
    for (unsigned term = 49; term > 1; term -= 2)
        series = 1.0 / term + ratio * series;
    double result = value * (1 + ratio * series);
    if (diagonal)
        result += half_pi / 2;
    return reciprocal ? half_pi - result : result;
}

static double distance_from_one(Decimal x, double working)
{
    if (x.scale == -10)
        return (double)(MANTISSA_LIMIT - x.mantissa) * 1e-10;
    if (x.scale == -9 && x.mantissa == MIN_MANTISSA)
        return 0;
    return 1 - working;
}

static double inverse_circular(Decimal x, unsigned mode, unsigned key)
{
    int negative = x.mantissa < 0;
    x.mantissa = magnitude(x);
    double value = decimal_to_working(x);
    double angle;
    if (key == ATAN) {
        angle = atan_working(value);
        if (negative)
            angle = -angle;
    } else {
        /* Form 1-|x| exactly at the input's decimal precision near one. */
        double distance = distance_from_one(x, value);
        double adjacent = decimal_working_sqrt(distance * (1 + value));
        if (key == ASIN) {
            angle = adjacent ? atan_working(value / adjacent) : half_pi;
            if (negative)
                angle = -angle;
        } else {
            angle = value ? atan_working(adjacent / value) : half_pi;
            if (negative)
                angle = 2 * half_pi - angle;
        }
    }
    return mode == RAD ? angle : angle * ((mode == GRAD ? 100 : 90) / half_pi);
}

static double log1p_working(double value)
{
    /* For larger inputs, keep the atanh argument small by scaling by two. */
    int exponent = 0;
    if (value > 1) {
        value += 1;
        while (value > 2) {
            value *= 0.5;
            ++exponent;
        }
        value -= 1;
    }
    double z = value / (2 + value);
    double squared = z * z;
    double series = 0;
    for (unsigned i = 35; i > 1; i -= 2)
        series = 1.0 / i + squared * series;
    return 2 * z * (1 + squared * series) + exponent * 0.69314718055994530942;
}

static Decimal hyperbolic(Decimal x, unsigned key, uint32_t *error)
{
    int negative = x.mantissa < 0;
    x.mantissa = magnitude(x);
    double value = decimal_to_working(x);
    double result;
    switch (key) {
    case ASINH:
        if (value > 1e10)
            result = log1p_working(value) + 0.69314718055994530942;
        else
            result = log1p_working(value + value * value / (1 + decimal_working_sqrt(1 + value * value)));
        break;
    case ACOSH: {
        if (value > 1e10)
            return decimal_from_working(log1p_working(value) + 0.69314718055994530942,
                                 0, error);
        double distance = x.scale == -9 ? (double)(x.mantissa - MIN_MANTISSA) * 1e-9
                                         : value - 1;
        return decimal_from_working(log1p_working(distance + decimal_working_sqrt(distance * (value + 1))),
                             0, error);
    }
    case ATANH: {
        double distance = distance_from_one(x, value);
        result = distance ? 0.5 * log1p_working(2 * value / distance) : 1e100;
        break;
    }
    default:
        if (key == TANH && value >= 14)
            result = 1;
        else if (value > 232)
            result = 1e100;
        else {
            int decade;
            double change = exp_reduced(value, &decade);
            double growth = (1 + change) * decimal_power10(decade);
            /* expm1 retains the significant digits when x is close to zero. */
            double excess = decade == 0 ? change : growth - 1;
            double sinh = excess * (1 + 1 / growth) * 0.5;
            double cosh = (growth + 1 / growth) * 0.5;
            if (key == COSH) {
                if (value < 0.1)
                    return round_near_one(excess * excess / (2 * growth), error);
                return decimal_from_working(cosh, 0, error);
            }
            result = key == TANH ? sinh / cosh : sinh;
        }
        if (key == COSH)
            return decimal_from_working(result, 0, error);
        break;
    }
    return decimal_from_working(negative ? -result : result, 0, error);
}

static void trig_key(Calculator *calc, unsigned key)
{
    Decimal x = calc->stack[0];
    int above_one = x.mantissa && (x.scale > -9 ||
                                   (x.scale == -9 && magnitude(x) > MIN_MANTISSA));
    int at_one = x.scale == -9 && magnitude(x) == MIN_MANTISSA;
    if (((key == ASIN || key == ACOS || key == ATANH) && above_one) ||
        (key == ACOSH && (x.mantissa <= 0 || (!above_one && !at_one)))) {
        calc->error = 2;
        return;
    }

    calc->last_x = x;
    if (key <= TAN)
        calc->stack[0] = circular(x, calc->angle_mode, key, &calc->error);
    else if (key <= ATAN)
        calc->stack[0] = decimal_from_working(inverse_circular(x, calc->angle_mode, key),
                                       0, &calc->error);
    else
        calc->stack[0] = hyperbolic(x, key, &calc->error);
}

/* Accumulate products before rounding so cancellation preserves the
   significant digits of the result. */
#define PRODUCT_LIMBS ((2 * (MAX_SCALE - MIN_SCALE) + 20) / DECIMAL_LIMB_DIGITS + 2)

static void add_product(int64_t *limbs, Decimal a, Decimal b, int scale)
{
    if (!a.mantissa || !b.mantissa)
        return;
    unsigned places = a.scale + b.scale - scale;
    unsigned index = places / DECIMAL_LIMB_DIGITS;
    uint64_t factor = 1;
    for (unsigned j = 0; j < places % DECIMAL_LIMB_DIGITS; ++j)
        factor *= 10;
    uint64_t left = magnitude(a);
    uint64_t right = magnitude(b);
    uint64_t low = (left % DECIMAL_LIMB_BASE) * right;
    uint64_t high = (left / DECIMAL_LIMB_BASE) * right + low / DECIMAL_LIMB_BASE;
    int sign = (a.mantissa < 0) == (b.mantissa < 0) ? 1 : -1;
    limbs[index] += sign * (int64_t)((low % DECIMAL_LIMB_BASE) * factor);
    limbs[index + 1] += sign * (int64_t)((high % DECIMAL_LIMB_BASE) * factor);
    limbs[index + 2] += sign * (int64_t)((high / DECIMAL_LIMB_BASE) * factor);
}

static Decimal accumulated_products(int64_t *limbs, unsigned size, int scale)
{
    const int64_t radix = DECIMAL_LIMB_BASE;
    int64_t carry = 0;
    for (unsigned j = 0; j < size; ++j) {
        int64_t total = limbs[j] + carry;
        int64_t digit = total % radix;
        if (digit < 0)
            digit += radix;
        limbs[j] = digit;
        carry = (total - digit) / radix;
    }
    int negative = carry < 0;
    if (negative) {
        for (unsigned j = 0; j < size; ++j) {
            int64_t total = -limbs[j] + carry + 1;
            limbs[j] = total < 0 ? total + radix : total;
            carry = total < 0 ? -2 : -1;
        }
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
        leading += limbs[size - 1] / place;
    }
    return (Decimal){negative ? -(int64_t)leading : (int64_t)leading, scale};
}

static Decimal product_sum_adjusted(Decimal a, Decimal b, Decimal c, Decimal d,
                                    int subtract_one)
{
    int first = a.scale + b.scale;
    int second = c.scale + d.scale;
    int scale = first < second ? first : second;
    if (subtract_one && scale > -18)
        scale = -18;
    int64_t limbs[PRODUCT_LIMBS];
    /* One spare limb accommodates the carry from shifting the top product. */
    int highest = first > second ? first : second;
    if (subtract_one && highest < -18)
        highest = -18;
    unsigned size = (unsigned)(highest - scale) / DECIMAL_LIMB_DIGITS + 4;
    for (unsigned j = 0; j < size; ++j)
        limbs[j] = 0;
    add_product(limbs, a, b, scale);
    add_product(limbs, c, d, scale);
    if (subtract_one)
        add_product(limbs, (Decimal){-(int64_t)MIN_MANTISSA, -9}, one, scale);
    return accumulated_products(limbs, size, scale);
}

static Decimal sum_products(const Decimal *left, const Decimal *right, unsigned count,
                            unsigned left_stride, unsigned right_stride, int subtract,
                            Decimal extra_left, Decimal extra_right)
{
    int has_extra = extra_left.mantissa != 0;
    int low = has_extra ? extra_left.scale + extra_right.scale : 2 * MAX_SCALE;
    int high = has_extra ? low : 2 * MIN_SCALE;
    for (unsigned i = 0; i < count; ++i) {
        int scale = left[i * left_stride].scale + right[i * right_stride].scale;
        if (scale < low)
            low = scale;
        if (scale > high)
            high = scale;
    }
    if (!count && !has_extra)
        return (Decimal){0, 0};

    /* The matrix pool limits each dot product to 64 terms. Signed limbs
       have room for the uncarried sum of all of them. */
    int64_t limbs[PRODUCT_LIMBS];
    unsigned size = (unsigned)(high - low) / DECIMAL_LIMB_DIGITS + 4;
    for (unsigned i = 0; i < size; ++i)
        limbs[i] = 0;
    for (unsigned i = 0; i < count; ++i) {
        Decimal term = left[i * left_stride];
        if (subtract)
            term.mantissa = -term.mantissa;
        add_product(limbs, term, right[i * right_stride], low);
    }
    if (has_extra)
        add_product(limbs, extra_left, extra_right, low);
    return accumulated_products(limbs, size, low);
}

Decimal decimal_dot(const Decimal *left, const Decimal *right, unsigned count,
                    unsigned left_stride, unsigned right_stride, uint32_t *error)
{
    Decimal sum = sum_products(left, right, count, left_stride, right_stride, 0,
                               (Decimal){0, 0}, (Decimal){0, 0});
    return normalize(sum.mantissa, sum.scale, error);
}

Decimal decimal_dot_read(DecimalReader read, const void *left, const void *right,
                         unsigned count, unsigned left_stride, unsigned right_stride,
                         const Decimal *residual, uint32_t *error)
{
    const int scale = 2 * MIN_SCALE;
    int64_t limbs[PRODUCT_LIMBS];
    for (unsigned i = 0; i < PRODUCT_LIMBS; ++i)
        limbs[i] = 0;
    for (unsigned i = 0; i < count; ++i) {
        Decimal term = read(left, i * left_stride);
        if (residual)
            term.mantissa = -term.mantissa;
        add_product(limbs, term, read(right, i * right_stride), scale);
    }
    if (residual)
        add_product(limbs, *residual, one, scale);
    Decimal sum = accumulated_products(limbs, PRODUCT_LIMBS, scale);
    return normalize(sum.mantissa, sum.scale, error);
}

static Decimal read_decimal_array(const void *source, unsigned index)
{
    const Decimal *values = source;
    return values[index];
}

Decimal decimal_absolute_sum_read(DecimalReader read, const void *source,
                                  unsigned count, uint32_t *error)
{
    const unsigned size = (MAX_SCALE - MIN_SCALE) / DECIMAL_LIMB_DIGITS + 4;
    int64_t limbs[(MAX_SCALE - MIN_SCALE) / DECIMAL_LIMB_DIGITS + 4];
    for (unsigned i = 0; i < size; ++i)
        limbs[i] = 0;
    for (unsigned i = 0; i < count; ++i) {
        Decimal value = read(source, i);
        if (value.mantissa < 0)
            value.mantissa = -value.mantissa;
        add_product(limbs, value, one, MIN_SCALE + one.scale);
    }
    Decimal sum = accumulated_products(limbs, size, MIN_SCALE + one.scale);
    return normalize(sum.mantissa, sum.scale, error);
}

Decimal decimal_absolute_sum(const Decimal *values, unsigned count, uint32_t *error)
{
    return decimal_absolute_sum_read(read_decimal_array, values, count, error);
}

Decimal decimal_residual(const Decimal *row, const Decimal *solution, unsigned count,
                         Decimal rhs)
{
    /* The residual is working data and may lie outside the stored range. */
    return sum_products(row, solution, count, 1, 1, 1, rhs, one);
}

Decimal decimal_rounded_residual(const Decimal *left, const Decimal *right, unsigned count,
                                 unsigned right_stride, Decimal rhs, uint32_t *error)
{
    Decimal sum = sum_products(left, right, count, 1, right_stride, 1, rhs, one);
    return normalize(sum.mantissa, sum.scale, error);
}

static Decimal sum_squares(DecimalReader read, const void *source, unsigned count, Decimal midpoint)
{
    /* A midpoint can extend two places below the stored range. */
    const int scale = 2 * MIN_SCALE - 4;
    int64_t limbs[PRODUCT_LIMBS];
    for (unsigned i = 0; i < PRODUCT_LIMBS; ++i)
        limbs[i] = 0;
    for (unsigned i = 0; i < count; ++i) {
        Decimal value = read(source, i);
        add_product(limbs, value, value, scale);
    }
    Decimal negative = {-midpoint.mantissa, midpoint.scale};
    add_product(limbs, negative, midpoint, scale);
    return accumulated_products(limbs, PRODUCT_LIMBS, scale);
}

Decimal decimal_euclidean_norm_read(DecimalReader read, const void *source,
                                    unsigned count, uint32_t *error)
{
    const Decimal zero = {0, 0};
    Decimal squares = sum_squares(read, source, count, zero);
    if (!squares.mantissa)
        return zero;
    double value = (double)squares.mantissa;
    int scale = squares.scale;
    if (scale % 2) {
        value *= 10;
        --scale;
    }
    value = decimal_working_sqrt(value);
    scale /= 2;
    while (value >= MANTISSA_LIMIT) {
        value /= 10;
        ++scale;
    }
    while (value < MIN_MANTISSA) {
        value *= 10;
        --scale;
    }
    int64_t closest = (int64_t)(value + 0.5);
    if (closest == MANTISSA_LIMIT) {
        closest /= 10;
        ++scale;
    }

    /* Compare with the squared midpoints in exact decimal arithmetic.
       The lower neighbor is ten times closer at the start of a decade. */
    Decimal lower = closest == MIN_MANTISSA ? (Decimal){closest * 100 - 5, scale - 2}
                                            : (Decimal){closest * 10 - 5, scale - 1};
    Decimal upper = {closest * 10 + 5, scale - 1};
    if (sum_squares(read, source, count, lower).mantissa < 0) {
        if (closest == MIN_MANTISSA) {
            closest = MANTISSA_LIMIT - 1;
            --scale;
        } else {
            --closest;
        }
    } else if (sum_squares(read, source, count, upper).mantissa >= 0) {
        ++closest;
    }
    return normalize(closest, scale, error);
}

Decimal decimal_euclidean_norm(const Decimal *values, unsigned count, uint32_t *error)
{
    return decimal_euclidean_norm_read(read_decimal_array, values, count, error);
}

/* A depth-first expansion still visits the same nonzero permutation
 * terms. Keep the row state in a compact array rather than recursive
 * call frames so the wide exponent accumulator can share physical SRAM. */
enum { EXACT_DETERMINANT_ORDER = 8 };

typedef struct {
    uint32_t product[11];
    int16_t scale;
    uint8_t length, columns, next_column;
    int8_t parity;
} DeterminantFrame;

static void add_determinant_term(const DeterminantFrame *frame, int minimum, int64_t *sum)
{
    unsigned places = frame->scale - minimum;
    unsigned index = places / DECIMAL_LIMB_DIGITS;
    uint32_t factor = 1;
    for (unsigned i = 0; i < places % DECIMAL_LIMB_DIGITS; ++i)
        factor *= 10;
    uint32_t carry = 0;
    for (unsigned i = 0; i < frame->length; ++i) {
        uint64_t digit = (uint64_t)frame->product[i] * factor + carry;
        carry = 0;
        if (digit >= DECIMAL_LIMB_BASE) {
            carry = digit / DECIMAL_LIMB_BASE;
            digit -= carry * DECIMAL_LIMB_BASE;
        }
        sum[index + i] += frame->parity * (int64_t)digit;
    }
    sum[index + frame->length] += frame->parity * (int64_t)carry;
}

static void determinant_terms(DecimalReader read, const void *source,
                              unsigned order, int minimum, int64_t *sum)
{
    DeterminantFrame frames[EXACT_DETERMINANT_ORDER + 1];
    frames[0].product[0] = 1;
    frames[0].scale = 0;
    frames[0].length = 1;
    frames[0].columns = (1u << order) - 1;
    frames[0].next_column = 0;
    frames[0].parity = 1;
    if (order == 2)
        service_math_watchdog();
    for (int row = 0; row >= 0;) {
        DeterminantFrame *frame = &frames[row];
        if ((unsigned)row == order) {
            add_determinant_term(frame, minimum, sum);
            --row;
            continue;
        }
        if (frame->next_column == order) {
            --row;
            continue;
        }
        unsigned column = frame->next_column++;
        unsigned bit = 1u << column;
        if (!(frame->columns & bit))
            continue;

        int sign = frame->parity;
        frame->parity = -sign;
        Decimal value = read(source, (unsigned)row * order + column);
        if (!value.mantissa)
            continue;
        DeterminantFrame *next = &frames[++row];
        next->scale = frame->scale + value.scale;
        next->columns = frame->columns ^ bit;
        next->next_column = 0;
        next->parity = value.mantissa < 0 ? -sign : sign;

        uint64_t carry = 0, multiplier = magnitude(value);
        unsigned used = frame->length;
        for (unsigned i = 0; i < frame->length; ++i) {
            uint64_t digit = frame->product[i] * multiplier + carry;
            carry = 0;
            if (digit >= DECIMAL_LIMB_BASE) {
                carry = digit / DECIMAL_LIMB_BASE;
                digit -= carry * DECIMAL_LIMB_BASE;
            }
            next->product[i] = digit;
        }
        while (carry) {
            next->product[used++] = carry % DECIMAL_LIMB_BASE;
            carry /= DECIMAL_LIMB_BASE;
        }
        next->length = used;
        if ((unsigned)row + 2 == order)
            service_math_watchdog();
    }
}

Decimal decimal_determinant_unrounded(DecimalReader read, const void *source, unsigned order)
{
    if (order > EXACT_DETERMINANT_ORDER)
        return (Decimal){0, 0};
    int minimum = 0, maximum = 0;
    for (unsigned i = 0; i < order; ++i) {
        int low = MAX_SCALE, high = MIN_SCALE;
        unsigned nonzero = 0;
        for (unsigned j = 0; j < order; ++j) {
            Decimal value = read(source, i * order + j);
            if (!value.mantissa)
                continue;
            ++nonzero;
            if (value.scale < low)
                low = value.scale;
            if (value.scale > high)
                high = value.scale;
        }
        if (!nonzero)
            return (Decimal){0, 0};
        minimum += low;
        maximum += high;
    }
    unsigned size = (unsigned)(maximum - minimum) / DECIMAL_LIMB_DIGITS + 12;
    int64_t limbs[size];
    for (unsigned i = 0; i < size; ++i)
        limbs[i] = 0;
    determinant_terms(read, source, order, minimum, limbs);
    return accumulated_products(limbs, size, minimum);
}

Decimal decimal_determinant_read(DecimalReader read, const void *source, unsigned order,
                                 int *nonzero, uint32_t *error)
{
    Decimal sum = decimal_determinant_unrounded(read, source, order);
    if (nonzero)
        *nonzero = sum.mantissa != 0;
    return normalize(sum.mantissa, sum.scale, error);
}

Decimal decimal_determinant(const Decimal *square, unsigned order, int *nonzero, uint32_t *error)
{
    return decimal_determinant_read(read_decimal_array, square, order, nonzero, error);
}

static Decimal product_sum(Decimal a, Decimal b, Decimal c, Decimal d)
{
    return product_sum_adjusted(a, b, c, d, 0);
}

static Decimal negate(Decimal value)
{
    value.mantissa = -value.mantissa;
    return value;
}

static double working_magnitude(double real, double imag)
{
    return decimal_working_sqrt(real * real + imag * imag);
}

static double complex_argument(Decimal real, Decimal imag)
{
    double r = decimal_to_working(real), i = decimal_to_working(imag);
    double angle = r ? atan_working((i < 0 ? -i : i) / (r < 0 ? -r : r)) : half_pi;
    if (r < 0)
        angle = 2 * half_pi - angle;
    return i < 0 ? -angle : angle;
}

static double complex_log_radius(Decimal real, Decimal imag)
{
    real.mantissa = magnitude(real);
    imag.mantissa = magnitude(imag);
    double r = decimal_to_working(real), i = decimal_to_working(imag);
    double squared = r * r + i * i;
    if (squared >= 0.5 && squared <= 1.5) {
        /* Binary64 subtraction can erase the radial correction near |z|=1. */
        Decimal delta = product_sum_adjusted(real, real, imag, imag, 1);
        return 0.5 * log1p_working(decimal_to_working(delta));
    }
    Decimal major = r >= i ? real : imag;
    double ratio = r >= i ? i / r : r / i;
    uint64_t divisor;
    int decade = split_log(major, &divisor);
    return decade * ln_10 + log_mantissa(major, divisor) +
           0.5 * log1p_working(ratio * ratio);
}

static void round_complex_polar(double reduced, unsigned quadrant, int negative,
                                double excess, int decade, Decimal *real,
                                Decimal *imag, uint32_t *error)
{
    double sine, cos_change;
    circular_series(reduced, &sine, &cos_change);
    double cosine = 1 + cos_change;
    rotate_circular(quadrant, negative, &sine, &cosine);
    double factor = 1 + excess;
    double correction = excess + factor * cos_change;
    if (!decade && correction > -0.01 && correction < 0.01) {
        Decimal unit = round_near_one(correction, error);
        if (quadrant & 1) {
            *real = decimal_from_working(factor * cosine, 0, error);
            *imag = sine < 0 ? negate(unit) : unit;
        } else {
            *real = cosine < 0 ? negate(unit) : unit;
            *imag = decimal_from_working(factor * sine, 0, error);
        }
        return;
    }
    *real = decimal_from_working(factor * cosine, decade, error);
    *imag = decimal_from_working(factor * sine, decade, error);
}

static void complex_exponential(Decimal x, Decimal xi, int base10, Decimal *real,
                                Decimal *imag, uint32_t *error)
{
    double value = decimal_to_working(x);
    double growth = base10 ? value * ln_10 : value;
    if (!xi.mantissa || growth < -100 * ln_10) {
        *real = base10 ? ten_to_power(x, error) : exponential(growth, error);
        *imag = (Decimal){0, 0};
        return;
    }

    unsigned quadrant = 0;
    int negative = xi.mantissa < 0;
    xi.mantissa = magnitude(xi);
    double reduced = reduce_phase(xi, &quadrant, base10);
    /* Carry the radial scale separately until the two components are rounded. */
    int decade = 300;
    double excess = 0;
    if (growth <= 600) {
        if (base10) {
            decade = (int)(value + (value < 0 ? -0.5 : 0.5));
            excess = exp_series((value - decade) * ln_10);
        } else {
            excess = exp_reduced(growth, &decade);
        }
    }
    round_complex_polar(reduced, quadrant, negative, excess, decade, real, imag, error);
}

static double working_absolute(double value)
{
    return value < 0 ? -value : value;
}

/* Express arg(y) as a multiple of pi/4 plus a small correction.
   Axis and diagonal bases have an exact multiple, even on the branch cut. */
static int power_octant(Decimal y, Decimal yi, double *offset)
{
    double r = working_absolute(decimal_to_working(y)), i = working_absolute(decimal_to_working(yi));
    int quadrant;
    if (r == i) {
        quadrant = y.mantissa < 0 ? 3 : 1;
        *offset = 0;
    } else if (r > i) {
        quadrant = y.mantissa < 0 ? 4 : 0;
        *offset = atan_working(i / r);
        if (y.mantissa < 0)
            *offset = -*offset;
    } else {
        quadrant = 2;
        *offset = atan_working(r / i);
        if (y.mantissa >= 0)
            *offset = -*offset;
    }
    if (yi.mantissa < 0) {
        *offset = -*offset;
        quadrant = -quadrant;
    }
    return quadrant;
}

static double power_octant_phase(Decimal x, int octant, int *quadrant)
{
    if (x.scale < -10)
        return decimal_to_working(x) * octant * (half_pi / 2);
    int64_t numerator = x.mantissa * octant;
    int64_t denominator = 2;
    for (int places = x.scale; places < 0; ++places)
        denominator *= 10;
    numerator %= 4 * denominator;
    for (int places = x.scale; places > 0 && numerator; --places)
        numerator = numerator * 10 % 8;
    *quadrant = (int)((numerator + (numerator < 0 ? -denominator / 2 : denominator / 2))
                      / denominator);
    return (double)(numerator - *quadrant * denominator) / denominator * half_pi;
}

static void multiply_complex(Decimal y, Decimal yi, Decimal x, Decimal xi,
                             Decimal *real, Decimal *imag, uint32_t *error)
{
    Decimal re = product_sum(y, x, negate(yi), xi);
    Decimal im = product_sum(y, xi, yi, x);
    *real = normalize(re.mantissa, re.scale, error);
    *imag = normalize(im.mantissa, im.scale, error);
}

static void divide_complex(Decimal y, Decimal yi, Decimal x, Decimal xi,
                           Decimal *real, Decimal *imag, uint32_t *error)
{
    double divisor = decimal_to_working(product_sum(x, x, xi, xi));
    *real = decimal_from_working(decimal_to_working(product_sum(y, x, yi, xi)) / divisor, 0, error);
    *imag = decimal_from_working(decimal_to_working(product_sum(yi, x, negate(y), xi)) / divisor, 0, error);
}

#if !defined(LE_NATIVE_MATH_PROBE) || defined(LE_RENODE_ONLY)
#include "complex_power_precise.inc"

static int complex_power_rounding_stable(double reduced, unsigned quadrant, double growth,
                                         double phase_terms, double growth_terms,
                                         Decimal real, Decimal imag, unsigned overflow)
{
    /* Require both ends of the working error margin to round alike.
     * The phase guard keeps the interval away from a quadrant boundary. */
    double phase_margin = 8e-15 * phase_terms;
    double growth_margin = 8e-15 * growth_terms;
    for (int radial = -1; radial <= 1; radial += 2) {
        int decade = 450;
        double bound = growth + radial * growth_margin;
        double excess = bound > 1000 ? 0 : exp_reduced(bound, &decade);
        for (int angular = -1; angular <= 1; angular += 2) {
            Decimal candidate_real, candidate_imag;
            uint32_t error = 0;
            round_complex_polar(reduced + angular * phase_margin,
                quadrant, 0, excess, decade, &candidate_real, &candidate_imag, &error);
            if (error != overflow ||
                candidate_real.mantissa != real.mantissa ||
                candidate_real.scale != real.scale || candidate_imag.mantissa != imag.mantissa ||
                candidate_imag.scale != imag.scale)
                return 0;
        }
    }
    return 1;
}
#endif

static unsigned complex_power(Decimal y, Decimal yi, Decimal x, Decimal xi,
                              Decimal *real, Decimal *imag)
{
    uint32_t error = 0;
    *real = *imag = (Decimal){0, 0};
    if (!y.mantissa && !yi.mantissa)
        return x.mantissa > 0 ? 0 : 2;
    if (!xi.mantissa) {
        if (!x.mantissa || (!yi.mantissa && (y.mantissa > 0 || integer_parity(x) >= 0))) {
            *real = power(y, x, &error);
            return error;
        }
        if (x.scale == -9) {
            switch (x.mantissa) {
            case INT64_C(1000000000):
                *real = y;
                *imag = yi;
                return 0;
            case -INT64_C(1000000000):
                divide_complex(one, *imag, y, yi, real, imag, &error);
                return error;
            case INT64_C(2000000000):
                {
                    Decimal re = product_sum(y, y, negate(yi), yi);
                    Decimal im = product_sum(y, yi, yi, y);
                    *real = normalize(re.mantissa, re.scale, &error);
                    *imag = normalize(im.mantissa, im.scale, &error);
                }
                return error;
            }
        }
    }

#if !defined(LE_NATIVE_MATH_PROBE) || defined(LE_RENODE_ONLY)
    Decimal axis = y.mantissa ? y : yi;
    if (xi.mantissa && (!y.mantissa || !yi.mantissa) && magnitude(axis) == MIN_MANTISSA) {
        /* With radius 10^n the original decimal exponent can be reduced
         * against pi/(2 ln(10)) without first rounding v*n*ln(10). */
        int power10 = axis.scale + 9;
        int octant = y.mantissa ? (y.mantissa < 0 ? 4 : 0) : (yi.mantissa < 0 ? -2 : 2);
        if (!power10 && !octant) {
            *real = one;
            return 0;
        }
        if (working_absolute(decimal_to_working(xi) * power10 * ln_10) > 128) {
            double radial = decimal_to_working(x) * power10 * ln_10;
            double angular = decimal_to_working(xi) * octant * (half_pi / 2);
            double growth = radial - angular;
            double growth_terms = working_absolute(radial) + working_absolute(angular);
            if (growth_terms > 1e4 && working_absolute(growth) < growth_terms * 0.1 + 1000)
                goto precise;
            if (growth < -100 * ln_10)
                return 0;
            unsigned quadrant = 0;
            int negative = (xi.mantissa < 0) != (power10 < 0);
            Decimal positive_xi = {magnitude(xi), xi.scale};
            unsigned multiplier = power10 < 0 ? -power10 : power10;
            double reduced = reduce_phase_multiple(positive_xi, &quadrant, 1, multiplier);
            if (negative) {
                reduced = -reduced;
                quadrant = -quadrant;
            }
            int axis_quadrant = 0;
            double axis_phase = power_octant_phase(x, octant, &axis_quadrant);
            double phase_terms = working_absolute(reduced) + working_absolute(axis_phase);
            reduced += axis_phase;
            quadrant += (unsigned)axis_quadrant;
            if (reduced > half_pi / 2) {
                reduced -= half_pi;
                ++quadrant;
            } else if (reduced < -half_pi / 2) {
                reduced += half_pi;
                --quadrant;
            }
            int decade = 450;
            double excess = growth > 1000 ? 0 : exp_reduced(growth, &decade);
            round_complex_polar(reduced, quadrant, 0, excess, decade,
                                real, imag, &error);
            /* Include the truncation of the fixed-point quadrant constant. */
            if (!complex_power_rounding_stable(reduced, quadrant, growth,
                    phase_terms + 0.001, growth_terms,
                    *real, *imag, error))
                goto precise;
            return error;
        }
    }
#endif

    double offset;
    int octant = power_octant(y, yi, &offset);
    double radius = complex_log_radius(y, yi);
    double u = decimal_to_working(x), v = decimal_to_working(xi);
    double radial_term = u * radius;
    double angular_term = v * (octant * (half_pi / 2) + offset);
    double growth = radial_term - angular_term;
    double growth_terms = working_absolute(radial_term) + working_absolute(angular_term);
    if (growth_terms > 1e4 && working_absolute(growth) < growth_terms * 0.1 + 1000)
        goto precise;
    if (growth < -100 * ln_10)
        return 0;

    int quadrant = 0;
    double axis_phase = power_octant_phase(x, octant, &quadrant);
    double angular_phase = u * offset, radial_phase = v * radius;
    double phase = axis_phase + angular_phase + radial_phase;
    double phase_terms = working_absolute(axis_phase) + working_absolute(angular_phase) +
                         working_absolute(radial_phase);
    /* These derived angles have binary64 uncertainty. Keep the error guard
       relative to the terms before their cancellation. */
#if !defined(LE_NATIVE_MATH_PROBE) || defined(LE_RENODE_ONLY)
    if (phase_terms > 4096)
#else
    if (phase_terms > 128)
#endif
        goto precise;
    int shift = (int)(phase / half_pi + (phase < 0 ? -0.5 : 0.5));
    double reduced = phase - shift * half_pi;
#if !defined(LE_NATIVE_MATH_PROBE) || defined(LE_RENODE_ONLY)
    if (phase_terms > 128) {
        /* This high part multiplies exactly over the guarded quadrant range. */
        const double half_pi_high = 0x1.921fb544p0;
        const double half_pi_low = 6.07710050650619224932e-11;
        reduced = (phase - shift * half_pi_high) - shift * half_pi_low;
    }
#endif
    if (working_absolute(reduced) < phase_terms * 0.0002)
        goto precise;
    int decade = 450;
    double excess = growth > 1000 ? 0 : exp_reduced(growth, &decade);
    round_complex_polar(reduced, (unsigned)(quadrant + shift), 0, excess, decade,
                        real, imag, &error);
#if !defined(LE_NATIVE_MATH_PROBE) || defined(LE_RENODE_ONLY)
    if (!complex_power_rounding_stable(
            reduced, (unsigned)(quadrant + shift), growth, phase_terms, growth_terms,
            *real, *imag, error))
        goto precise;
#endif
    return error;
precise:
#if !defined(LE_NATIVE_MATH_PROBE) || defined(LE_RENODE_ONLY)
    return complex_power_precise(y, yi, x, xi, real, imag);
#else
    return 3;
#endif
}

#if !defined(LE_NATIVE_MATH_PROBE) || defined(LE_RENODE_ONLY)
typedef struct {
    double real, imaginary;
} ComplexWorking;

static double complex_value(Decimal value)
{
    if (value.scale < 0)
        return (double)value.mantissa / decimal_power10(-value.scale);
    return decimal_to_working(value);
}

static double atan2_working(double y, double x)
{
    if (!y)
        return x < 0 ? 2 * half_pi : 0;
    double angle = x ? atan_working(working_absolute(y / x)) : half_pi;
    if (x < 0)
        angle = 2 * half_pi - angle;
    return y < 0 ? -angle : angle;
}

static unsigned circular_pair(Decimal angle, unsigned mode, double *sine, double *cosine,
                              double *change)
{
    unsigned quadrant = 0;
    int negative = angle.mantissa < 0;
    angle.mantissa = magnitude(angle);
    double reduction = mode == RAD && angle.scale < -9
        ? complex_value(angle) : reduce_angle(angle, mode, &quadrant);
    circular_series(reduction, sine, change);
    if (mode == DEG && working_absolute(reduction) == (1.0 / 3) * half_pi)
        *sine = reduction < 0 ? -0.5 : 0.5;
    *cosine = 1 + *change;
    rotate_circular(quadrant, negative, sine, cosine);
    return quadrant;
}

static double exp_working(double value)
{
    double decades = value / ln_10;
    int decade = (int)(decades + (decades < 0 ? -0.5 : 0.5));
    /* The low bits of the high term are zero, so decade times high is exact. */
    double residual = (value - decade * 0x1.26bb1bbb00000p+1) -
                      decade * 0.000000000155192086377000244;
    return (1 + exp_series(residual)) * decimal_power10(decade);
}

static Decimal round_complex_unit(double change, int negative, uint32_t *error)
{
    if (change >= 0) {
        Decimal value = round_near_one(change, error);
        return negative ? negate(value) : value;
    }
    double steps = -change * MANTISSA_LIMIT;
    int64_t loss = (int64_t)(steps + 0.5);
    if (steps == loss - 0.5)
        --loss;
    int64_t mantissa = MANTISSA_LIMIT - loss;
    return normalize(negative ? -mantissa : mantissa, -10, error);
}

static ComplexWorking complex_circular(Decimal angle, Decimal height, unsigned key,
                                       Decimal *unit, uint32_t *error)
{
    double sine, cosine, change;
    unsigned quadrant = circular_pair(angle, RAD, &sine, &cosine, &change);
    double y = complex_value(height);
    double magnitude_y = working_absolute(y);
    if (key == TAN && magnitude_y > 1) {
        /* Scale by exp(-2|y|) to avoid overflow in tan's asymptotes. */
        double t = magnitude_y <= 240 ? exp_working(-2 * magnitude_y) : 0;
        double complement = 1 - t;
        double divisor = complement * complement + 4 * cosine * cosine * t;
        return (ComplexWorking){4 * sine * cosine * t / divisor,
                               (y < 0 ? -1 : 1) * complement * (1 + t) / divisor};
    }
    /* Above this height at least one component exceeds the stored range.
       Keep a finite multiplier so an exact zero component stays zero. */
    double scaled = magnitude_y < 600 ? magnitude_y : 600;
    double growth = exp_working(scaled);
    double excess = scaled < 0.5 ? exp_series(scaled) : growth - 1;
    double sinh = excess * (1 + 1 / growth) * (y < 0 ? -0.5 : 0.5);
    double cosh = 0.5 * (growth + 1 / growth);
    if (magnitude_y <= 1 &&
        ((key == SIN && (quadrant & 1)) || (key == COS && !(quadrant & 1)))) {
        double radial_change = excess * excess / (2 * growth);
        double correction = radial_change + (1 + radial_change) * change;
        if (working_absolute(correction) < 0.01)
            *unit = round_complex_unit(correction, (key == SIN ? sine : cosine) < 0, error);
    }
    if (key == SIN)
        return (ComplexWorking){sine * cosh, cosine * sinh};
    if (key == COS)
        return (ComplexWorking){cosine * cosh, -sine * sinh};
    double divisor = cosine * cosine + sinh * sinh;
    return (ComplexWorking){sine * cosine / divisor, sinh * cosh / divisor};
}

/* Keep |coordinate|-1 accurate on either side of the inverse branch point. */
static double branch_distance(Decimal coordinate, double absolute)
{
    coordinate.mantissa = magnitude(coordinate);
    if (coordinate.scale == -9)
        return (double)(coordinate.mantissa - MIN_MANTISSA) * 1e-9;
    return -distance_from_one(coordinate, absolute);
}

static ComplexWorking complex_arc(Decimal re, Decimal im, unsigned key)
{
    double x = working_absolute(complex_value(re));
    double y = complex_value(im);
    double distance = branch_distance(re, x);
    double plus = x + 1;
    double minus = working_absolute(distance);
    /* a = (|z+1|+|z-1|)/2. Accumulate its differences from 1 and |x|
       without subtracting nearly equal square roots. */
    double correction = 0;
    if (y) {
        double square = y * y;
        correction = 0.5 * (square / (working_magnitude(plus, y) + plus) +
                            square / (working_magnitude(minus, y) + minus));
    }
    double above_one = (distance > 0 ? distance : 0) + correction;
    double above_x = (distance < 0 ? -distance : 0) + correction;
    double adjacent = decimal_working_sqrt(above_x * (1 + above_one + x));
    double height = log1p_working(above_one + decimal_working_sqrt(above_one * (2 + above_one)));
    int negative_x = re.mantissa < 0;
    if (key == ACOSH) {
        double angle = atan2_working(adjacent, negative_x ? -x : x);
        return (ComplexWorking){height, y < 0 ? -angle : angle};
    }
    int negative_height = y < 0 || (!y && !negative_x);
    if (key == ACOS) {
        double angle = atan2_working(adjacent, negative_x ? -x : x);
        return (ComplexWorking){angle, negative_height ? height : -height};
    }
    double angle = atan2_working(x, adjacent);
    return (ComplexWorking){negative_x ? -angle : angle, negative_height ? -height : height};
}

static ComplexWorking complex_atan(Decimal re, Decimal im, uint32_t *error)
{
    double x = complex_value(re), y = complex_value(im);
    double abs_y = working_absolute(y);
    double distance = branch_distance(im, abs_y);
    double divisor = x * x + distance * distance;
    if (!divisor) {
        *error = 2;
        return (ComplexWorking){0, 0};
    }

    double radius_delta = 1 - x * x - y * y;
    if (working_absolute(radius_delta) < 0.5)
        radius_delta = -complex_value(product_sum_adjusted(re, re, im, im, 1));
    double angle = !x && radius_delta < 0 ? (y < 0 ? -half_pi : half_pi)
                                        : 0.5 * atan2_working(2 * x, radius_delta);
    double height = 0.25 * log1p_working(4 * abs_y / divisor);
    return (ComplexWorking){angle, y < 0 ? -height : height};
}

static Decimal round_atan_height(Decimal re, Decimal im, double height, uint32_t *error)
{
    double x = working_absolute(complex_value(re));
    double y = working_absolute(complex_value(im));
    if (!im.mantissa || y > 1e-4 || x < 0.9999 || x > 1.0001)
        return decimal_from_working(height, 0, error);

    /* For tiny y near |x| = 1, round y/2 plus the correction separately.
       Adding them in binary64 can erase the side of a decimal midpoint. */
    double delta = complex_value(product_sum_adjusted(re, re, im, im, 1));
    double t = 2 * y / (2 + delta);
    double square = t * t;
    double relative = (-delta + 2 * square * (1.0 / 3 + square *
                       (1.0 / 5 + square / 7))) / (2 + delta);
    int64_t base = magnitude(im) * UINT64_C(50000000);
    double adjustment = base * relative;
    int64_t offset = (int64_t)adjustment;
    if (offset > adjustment)
        --offset;
    int64_t mantissa = base + offset;
    return normalize(im.mantissa < 0 ? -mantissa : mantissa, im.scale - 8, error);
}

static ComplexWorking complex_trig(Decimal re, Decimal im, unsigned key,
                                   Decimal *real_unit, Decimal *imag_unit, uint32_t *error)
{
    if (key <= TAN)
        return complex_circular(re, im, key, real_unit, error);
    if (key <= ACOS || key == ACOSH)
        return complex_arc(re, im, key);
    if (key == ATAN)
        return complex_atan(re, im, error);
    if (key == ASINH || key == ATANH) {
        /* asinh(z) = -i asin(iz) and atanh(z) = -i atan(iz). */
        ComplexWorking value = key == ASINH ? complex_arc(negate(im), re, ASIN)
                                           : complex_atan(negate(im), re, error);
        return (ComplexWorking){value.imaginary, -value.real};
    }
    /* sinh(z) = -i sin(iz), cosh(z) = cos(iz), tanh(z) = -i tan(iz). */
    if (key == COSH)
        return complex_circular(negate(im), re, COS, real_unit, error);
    ComplexWorking value = complex_circular(negate(im), re, key - SINH + SIN, imag_unit, error);
    *imag_unit = negate(*imag_unit);
    return (ComplexWorking){value.imaginary, -value.real};
}

static ComplexWorking complex_coordinates(Decimal re, Decimal im, unsigned mode, unsigned key,
                                          Decimal *real_exact, Decimal *imag_exact, uint32_t *error)
{
    double x = complex_value(re);
    if (key == TO_RECTANGULAR) {
        double sine, cosine, change;
        circular_pair(im, mode, &sine, &cosine, &change);
        /* At multiples of 30 degrees a component can be exactly half the
           magnitude. Multiply that component in decimal to round ties. */
        if (mode == DEG) {
            const Decimal half = {5000000000, -10};
            if (working_absolute(cosine) == 0.5)
                *real_exact = decimal_multiply(re, cosine < 0 ? negate(half) : half, error);
            if (working_absolute(sine) == 0.5)
                *imag_exact = decimal_multiply(re, sine < 0 ? negate(half) : half, error);
        }
        return (ComplexWorking){x * cosine, x * sine};
    }
    double y = complex_value(im);
    double phase = atan2_working(y, x);
    if (mode != RAD)
        phase *= (mode == GRAD ? 100 : 90) / half_pi;
    return (ComplexWorking){working_magnitude(x, y), phase};
}

static void coordinate_key(Calculator *calc, unsigned key)
{
    Decimal x = calc->stack[0];
    Decimal ordinate = calc->complex_mode ? calc->imaginary[0] : calc->stack[1];
    Decimal real_exact = {0, 0}, ordinate_exact = {0, 0};
    uint32_t error = 0;
    ComplexWorking value = complex_coordinates(x, ordinate, calc->angle_mode, key,
                                               &real_exact, &ordinate_exact, &error);
    if (!error) {
        Decimal real = real_exact.mantissa ? real_exact : decimal_from_working(value.real, 0, &error);
        Decimal second = ordinate_exact.mantissa ? ordinate_exact
                         : decimal_from_working(value.imaginary, 0, &error);
        calc->last_x = x;
        calc->stack[0] = real;
        if (calc->complex_mode) {
            calc->last_imaginary = ordinate;
            calc->imaginary[0] = second;
        } else {
            calc->stack[1] = second;
        }
    }
    calc->error = error;
}

static Decimal convert_angle(Decimal x, unsigned key, uint32_t *error)
{
    Decimal factor = key == TO_RADIANS ? (Decimal){1745329251994, -14}
                                      : (Decimal){5729577951308, -11};
    Decimal result = decimal_lu_product(factor, x);
    return normalize(result.mantissa, result.scale, error);
}

static Decimal convert_hours(Decimal x, unsigned key, uint32_t *error)
{
    if (!x.mantissa || x.scale >= 0)
        return x;
    uint64_t digits = magnitude(x);
    if (key == TO_HOURS && x.scale < -11) {
        Decimal ratio = {3600000000, -10}; /* 3600 seconds in the four H.MMSS places. */
        return decimal_divide(x, ratio, error);
    }
    if (x.scale < -11) {
        uint64_t minutes = (digits * 6 + 5) / 10;
        uint64_t packed = (minutes * 6 + 5) / 10;
        return normalize(x.mantissa < 0 ? -(int64_t)packed : (int64_t)packed, x.scale, error);
    }

    int scale = x.scale;
    uint64_t padding = 1;
    while (scale > -4) {
        padding *= 10;
        --scale;
    }
    digits *= padding;
    uint64_t hour = 1;
    for (int i = scale; i < 0; ++i)
        hour *= 10;
    uint64_t fraction = digits % hour;
    uint64_t whole_hours = digits - fraction;
    if (key == TO_HMS) {
        /* Round both packed stages at the decimal place of the input's last digit. */
        uint64_t minute_unit = 10 * padding;
        digits = ((whole_hours * 10 + fraction * 6 + minute_unit / 2) / minute_unit) * padding;
        fraction = digits % hour;
    }
    uint64_t hundredth = hour / 100;
    uint64_t seconds = fraction % hundredth;
    uint64_t result;
    if (key == TO_HMS) {
        uint64_t second_unit = 100 * padding;
        result = ((digits - seconds) * 100 + seconds * 60 + second_unit / 2) / second_unit;
        scale = x.scale;
    } else {
        uint64_t minutes = fraction - seconds;
        /* Packed minutes and seconds convert by 15/9 and 25/9 respectively. */
        result = (whole_hours * 9 + minutes * 15 + seconds * 25) * 100000 / 9;
        scale -= 5;
    }
    return normalize(x.mantissa < 0 ? -(int64_t)result : (int64_t)result, scale, error);
}

static uint64_t counting_integer(Decimal value)
{
    if (!value.mantissa)
        return 0;
    if (value.mantissa < 0 || value.scale > 0 || integer_parity(value) < 0)
        return UINT64_MAX;
    uint64_t integer = value.mantissa;
    for (int place = value.scale; place < 0; ++place)
        integer /= 10;
    return integer;
}

static Decimal counting_factor(uint64_t numerator, uint64_t denominator)
{
    numerator *= UINT64_C(100000000);
    uint64_t quotient = numerator / denominator;
    uint64_t remainder = numerator % denominator;
    int scale = -8;
    while (quotient < UINT64_C(1000000000000)) {
        remainder *= 10;
        quotient = quotient * 10 + remainder / denominator;
        remainder %= denominator;
        --scale;
    }
    return lu_working((Decimal){(int64_t)quotient, scale});
}

static Decimal counting_product(Decimal a, Decimal b)
{
    const uint64_t base = UINT64_C(1000000);
    uint64_t left_high = (uint64_t)a.mantissa / base;
    uint64_t left_low = (uint64_t)a.mantissa % base;
    uint64_t right_high = (uint64_t)b.mantissa / base;
    uint64_t right_low = (uint64_t)b.mantissa % base;
    uint64_t cross = left_high * right_low + left_low * right_high;
    uint64_t high = left_high * right_high + (cross + left_low * right_low / base) / base;
    return lu_working((Decimal){(int64_t)high, a.scale + b.scale + 12});
}

static Decimal number_part(Decimal value, unsigned key, uint32_t *error)
{
    if (value.scale >= 0)
        return key == INTEGER_PART ? value : (Decimal){0, 0};
    if (value.scale <= -10)
        return key == FRACTIONAL_PART ? value : (Decimal){0, 0};
    int64_t unit = 1;
    for (int place = value.scale; place < 0; ++place)
        unit *= 10;
    int64_t fraction = value.mantissa % unit;
    return normalize(key == INTEGER_PART ? value.mantissa - fraction : fraction,
                     value.scale, error);
}

static int64_t gamma_chop(double value, int *scale)
{
    if (!value)
        return 0;
    double mag = value < 0 ? -value : value;
    while (mag >= 10000000000000.0) {
        mag /= 10;
        ++*scale;
    }
    while (mag < 1000000000000.0) {
        mag *= 10;
        --*scale;
    }
    int64_t mantissa = (int64_t)mag;
    return value < 0 ? -mantissa : mantissa;
}

static double gamma_working(double value)
{
    int scale = 0;
    int64_t mantissa = gamma_chop(value, &scale);
    return (double)mantissa / decimal_power10(-scale);
}

static Decimal factorial(Decimal x, uint32_t *error)
{
    if (!x.mantissa)
        return (Decimal){MIN_MANTISSA, -9};
    if (integer_parity(x) >= 0) {
        if (x.mantissa < 0 || x.scale >= -7 ||
            (x.scale == -8 && x.mantissa >= INT64_C(7000000000)))
            return normalize(x.mantissa < 0 ? -(int64_t)MIN_MANTISSA : (int64_t)MIN_MANTISSA,
                             MAX_SCALE + 1, error);
        uint64_t count = counting_integer(x);
        Decimal product = {INT64_C(1000000000000), -12};
        for (unsigned i = 2; i <= count; ++i)
            product = lu_working((Decimal){product.mantissa * i, product.scale});
        return normalize(product.mantissa, product.scale, error);
    }
    if (x.scale >= -7 || (x.scale == -8 && x.mantissa >= INT64_C(7000000000)))
        return x.mantissa < 0 ? (Decimal){0, 0} : normalize(MIN_MANTISSA, MAX_SCALE + 1, error);

    /* Separate the fractional offset before argument reduction so that a
       recurrence factor close to zero retains the input's decimal precision. */
    int integer = 0;
    int64_t remainder = x.mantissa;
    if (x.scale >= -10) {
        int64_t unit = 1;
        for (int place = x.scale; place < 0; ++place)
            unit *= 10;
        integer = (int)(remainder / unit);
        remainder %= unit;
        if (2 * remainder > unit) {
            ++integer;
            remainder -= unit;
        } else if (-2 * remainder > unit) {
            --integer;
            remainder += unit;
        }
    }
    double fraction = decimal_to_working((Decimal){remainder, x.scale});
    int steps = 3 - integer - (fraction > 0);
    if (steps < 0)
        steps = 0;
    double z = integer + 1 + steps + fraction;

    /* Nut 1437–149b uses a continued fraction in 12z² to correct
       (z−1/2) ln(z) − z + ln(sqrt(2π)) before undoing the argument shift. */
    double t = 12 * z * z;
    double a = t + 30.348 - 495.92 / (t + 55);
    double b = 7 * t + 65.351 - 535.92 / a;
    double correction = z / (t + 0.4 - 8.48 / b);
    double divisor = z >= 31.622776601683793 ? 100 : z >= 3.162277660168379 ? 10 : 1;
    double log_z = log_ratio((z - divisor) / (z + divisor));
    log_z += divisor == 100 ? 2 * ln_10 : divisor == 10 ? ln_10 : 0;
    double power_log = gamma_working((z - 0.5) * gamma_working(log_z));
    double adjustment = gamma_working(0.918938533207 + correction - z);
    double log_gamma = gamma_working(power_log + adjustment);
    int decade;
    double coefficient = 1.0 + exp_reduced(log_gamma, &decade);
    int64_t mantissa = gamma_chop(coefficient, &decade);
    while (steps) {
        mantissa = gamma_chop((double)mantissa / (integer + steps + fraction), &decade);
        --steps;
    }
    return normalize(mantissa, decade, error);
}

static void counting_key(Calculator *calc, unsigned key)
{
    Decimal x = calc->stack[0];
    uint64_t n = counting_integer(calc->stack[1]);
    uint64_t k = counting_integer(x);
    if (n == UINT64_MAX || k > n) {
        calc->error = 2;
        return;
    }
    if (key == COMBINATION && k > n - k)
        k = n - k;
    /* Nut forms (n-k+i)/i, truncates the ratio and the running product
     * to 13 digits, then rounds the final result to the stored format. */
    Decimal product = {INT64_C(1000000000000), -12};
    for (uint64_t i = 1; i <= k; ++i) {
        Decimal factor = counting_factor(n - k + i, key == COMBINATION ? i : 1);
        product = counting_product(product, factor);
        if (product.scale > MAX_SCALE - 3)
            break;
        service_math_watchdog();
    }
    calc->last_x = x;
    calc->stack[0] = normalize(product.mantissa, product.scale, &calc->error);
    calc->stack[1] = calc->stack[2];
    calc->stack[2] = calc->stack[3];
    if (calc->complex_mode) {
        calc->last_imaginary = calc->imaginary[0];
        calc->imaginary[0] = calc->imaginary[1];
        calc->imaginary[1] = calc->imaginary[2];
        calc->imaginary[2] = calc->imaginary[3];
    }
}
#endif

static void complex_key(Calculator *calc, unsigned key)
{
    Decimal x = calc->stack[0], xi = calc->imaginary[0];
    Decimal y = calc->stack[1], yi = calc->imaginary[1];
    Decimal real, imag;
    int drop = key == PLUS || key == MINUS || key == MULTIPLY || key == DIVIDE || key == POWER;
    uint32_t error = 0;
    switch (key) {
#if !defined(LE_NATIVE_MATH_PROBE) || defined(LE_RENODE_ONLY)
    case TO_RECTANGULAR: case TO_POLAR:
        coordinate_key(calc, key);
        return;
    case TO_HMS: case TO_HOURS:
        real = convert_hours(x, key, &error);
        imag = xi;
        break;
    case TO_RADIANS: case TO_DEGREES:
        real = convert_angle(x, key, &error);
        imag = xi;
        break;
    case PERCENT:
        real = decimal_multiply(y, (Decimal){x.mantissa, x.scale - 2}, &error);
        imag = xi;
        break;
    case DELTA_PERCENT:
        if (!y.mantissa) {
            calc->error = 2;
            return;
        }
        real = delta_percent(x, y, &error);
        imag = xi;
        break;
    case COMBINATION: case PERMUTATION:
        counting_key(calc, key);
        return;
    case INTEGER_PART: case FRACTIONAL_PART:
        real = number_part(x, key, &error);
        imag = xi;
        break;
    case FACTORIAL:
        real = factorial(x, &error);
        imag = xi;
        break;
    case SIN: case COS: case TAN:
    case SINH: case COSH: case TANH:
    case ASIN: case ACOS: case ATAN:
    case ASINH: case ACOSH: case ATANH: {
        Decimal real_exact = {0, 0}, imag_exact = {0, 0};
        ComplexWorking value = complex_trig(x, xi, key, &real_exact, &imag_exact, &error);
        if (error) {
            calc->error = error;
            return;
        }
        if (key == ATANH)
            real = round_atan_height(negate(xi), x, value.real, &error);
        else
            real = real_exact.mantissa ? real_exact : decimal_from_working(value.real, 0, &error);
        if (key == ATAN)
            imag = round_atan_height(x, xi, value.imaginary, &error);
        else
            imag = imag_exact.mantissa ? imag_exact : decimal_from_working(value.imaginary, 0, &error);
        break;
    }
#endif
    case POWER:
        error = complex_power(y, yi, x, xi, &real, &imag);
        if (error >= 2) {
            calc->error = error;
            return;
        }
        break;
    case LN:
    case LOG: {
        if (!x.mantissa && !xi.mantissa) {
            calc->error = 2;
            return;
        }
        double scale = key == LOG ? 1 / ln_10 : 1;
        if (!x.mantissa || !xi.mantissa) {
            Decimal axis = x.mantissa ? x : xi;
            axis.mantissa = magnitude(axis);
            real = logarithm(axis, key, &error);
        } else {
            real = decimal_from_working(complex_log_radius(x, xi) * scale, 0, &error);
        }
        imag = decimal_from_working(complex_argument(x, xi) * scale, 0, &error);
        break;
    }
    case E_TO_X:
    case TEN_TO_X:
        complex_exponential(x, xi, key == TEN_TO_X, &real, &imag, &error);
        break;
    case PLUS:
    case MINUS:
        real = decimal_add(y, key == MINUS ? negate(x) : x, &error);
        imag = decimal_add(yi, key == MINUS ? negate(xi) : xi, &error);
        break;
    case SQUARE:
        y = x;
        yi = xi;
        /* A square uses the same products without dropping the stack. */
        /* fall through */
    case MULTIPLY:
        multiply_complex(y, yi, x, xi, &real, &imag, &error);
        break;
    case RECIPROCAL:
        y = one;
        yi = (Decimal){0, 0};
        /* fall through */
    case DIVIDE:
        if (!x.mantissa && !xi.mantissa) {
            calc->error = 2;
            return;
        }
        divide_complex(y, yi, x, xi, &real, &imag, &error);
        break;
    case SQRT:
    case ABSOLUTE: {
        double r = decimal_to_working(x), i = decimal_to_working(xi);
        double radius = working_magnitude(r, i);
        if (key == ABSOLUTE) {
            real = decimal_from_working(radius, 0, &error);
            imag = (Decimal){0, 0};
        } else if (!xi.mantissa) {
            Decimal root = square_root(x.mantissa < 0 ? negate(x) : x);
            real = x.mantissa < 0 ? (Decimal){0, 0} : root;
            imag = x.mantissa < 0 ? root : (Decimal){0, 0};
        } else {
            double major = decimal_working_sqrt((radius + (r < 0 ? -r : r)) / 2);
            real = decimal_from_working(r < 0 ? (i < 0 ? -i : i) / (2 * major) : major,
                                 0, &error);
            imag = decimal_from_working(r < 0 ? (i < 0 ? -major : major) : i / (2 * major),
                                 0, &error);
        }
        break;
    }
    default:
        calc->error = 3; /* The native complex prototype has no handler. */
        return;
    }
    if (error)
        calc->error = error;
    calc->last_x = x;
    calc->last_imaginary = xi;
    calc->stack[0] = real;
    calc->imaginary[0] = imag;
    if (drop) {
        calc->stack[1] = calc->stack[2];
        calc->stack[2] = calc->stack[3];
        calc->imaginary[1] = calc->imaginary[2];
        calc->imaginary[2] = calc->imaginary[3];
    }
}

__attribute__((noinline))
void calculator_real_math(Calculator *calc, unsigned key)
{
    if (key >= SIN && key <= ATANH) {
        trig_key(calc, key);
        return;
    }
    Decimal x = calc->stack[0];
    Decimal y = calc->stack[1];
    switch (key) {
#if !defined(LE_NATIVE_MATH_PROBE) || defined(LE_RENODE_ONLY)
    case TO_RECTANGULAR: case TO_POLAR:
        coordinate_key(calc, key);
        break;
    case TO_HMS: case TO_HOURS:
        calc->last_x = x;
        calc->stack[0] = convert_hours(x, key, &calc->error);
        break;
    case TO_RADIANS: case TO_DEGREES:
        calc->last_x = x;
        calc->stack[0] = convert_angle(x, key, &calc->error);
        break;
    case COMBINATION: case PERMUTATION:
        counting_key(calc, key);
        break;
    case INTEGER_PART: case FRACTIONAL_PART:
        calc->last_x = x;
        calc->stack[0] = number_part(x, key, &calc->error);
        break;
    case FACTORIAL:
        calc->last_x = x;
        calc->stack[0] = factorial(x, &calc->error);
        break;
#endif
    case MINUS:
    case PLUS:
    case MULTIPLY:
    case DIVIDE:
    case POWER:
        if ((key == DIVIDE && !x.mantissa) ||
            (key == POWER && ((!y.mantissa && x.mantissa <= 0) ||
                             (y.mantissa < 0 && integer_parity(x) < 0)))) {
            calc->error = 2;
            break;
        }
        calc->last_x = x;
        if (key == POWER) {
            calc->stack[0] = power(y, x, &calc->error);
        } else if (key == MULTIPLY) {
            calc->stack[0] = decimal_multiply(y, x, &calc->error);
        } else if (key == DIVIDE) {
            calc->stack[0] = decimal_divide(y, x, &calc->error);
        } else {
            if (key == MINUS)
                x.mantissa = -x.mantissa;
            calc->stack[0] = decimal_add(y, x, &calc->error);
        }
        calc->stack[1] = calc->stack[2];
        calc->stack[2] = calc->stack[3];
        break;
    case SQUARE:
    case E_TO_X:
    case TEN_TO_X:
    case RECIPROCAL:
    case PERCENT:
    case DELTA_PERCENT:
        if ((key == RECIPROCAL && !x.mantissa) ||
            (key == DELTA_PERCENT && !y.mantissa)) {
            calc->error = 2;
            break;
        }
        calc->last_x = x;
        switch (key) {
        case SQUARE:
            calc->stack[0] = decimal_multiply(x, x, &calc->error);
            break;
        case E_TO_X:
            calc->stack[0] = exponential(decimal_to_working(x), &calc->error);
            break;
        case TEN_TO_X:
            calc->stack[0] = ten_to_power(x, &calc->error);
            break;
        case RECIPROCAL:
            calc->stack[0] = decimal_divide(one, x, &calc->error);
            break;
        case PERCENT:
            x.scale -= 2;
            calc->stack[0] = decimal_multiply(y, x, &calc->error);
            break;
        case DELTA_PERCENT:
            calc->stack[0] = delta_percent(x, y, &calc->error);
            break;
        }
        break;
    case ABSOLUTE:
        calc->last_x = x;
        calc->stack[0].mantissa = magnitude(x);
        break;
    case LN:
    case LOG:
        if (x.mantissa <= 0) {
            calc->error = 2;
            break;
        }
        calc->last_x = x;
        calc->stack[0] = logarithm(x, key, &calc->error);
        break;
    case SQRT:
        if (x.mantissa < 0) {
            calc->error = 2;
            break;
        }
        calc->last_x = x;
        calc->stack[0] = square_root(x);
        break;
    }
}

void calculator_math(Calculator *calc, unsigned key)
{
    if (calc->complex_mode)
        complex_key(calc, key);
    else
        calculator_real_math(calc, key);
}

void calculator_set_complex_mode(Calculator *calc, int enabled)
{
    if (calc->complex_mode != enabled) {
        for (unsigned j = 0; j < 4; ++j)
            calc->imaginary[j] = (Decimal){0, 0};
        calc->last_imaginary = (Decimal){0, 0};
        calc->complex_mode = enabled;
    }
}

void calculator_enter_imaginary(Calculator *calc, int exchange)
{
    calculator_set_complex_mode(calc, 1);
    Decimal real = calc->stack[0];
    if (exchange) {
        calc->stack[0] = calc->imaginary[0];
    } else {
        calc->stack[0] = calc->stack[1];
        calc->stack[1] = calc->stack[2];
        calc->stack[2] = calc->stack[3];
        calc->imaginary[1] = calc->imaginary[2];
        calc->imaginary[2] = calc->imaginary[3];
    }
    calc->imaginary[0] = real;
    calc->lift = 1;
    calc->retain_imaginary_entry = 0;
}

Decimal calculator_display(const Calculator *calc, int held)
{
    return held && calc->view_imaginary ? calc->imaginary[0] : calc->stack[0];
}

void calculator_lift(Calculator *calc)
{
    for (unsigned i = 3; i > 0; --i) {
        calc->stack[i] = calc->stack[i - 1];
        if (calc->complex_mode)
            calc->imaginary[i] = calc->imaginary[i - 1];
    }
}

void calculator_key(Calculator *calc, unsigned key)
{
    calc->view_imaginary = 0;
    if (calc->complex_flag) {
        unsigned flag = calc->complex_flag;
        calc->complex_flag = 0;
        if (key == 8)
            calculator_set_complex_mode(calc, flag == 1);
        return;
    }
    if (calc->selecting_fix) {
        calc->selecting_fix = 0;
        if (key < 10)
            calc->fix_digits = key;
        return;
    }
    if (key == SHIFT || key == SHIFT_G) {
        unsigned selected = key == SHIFT ? 1 : 2;
        calc->shift = calc->shift == selected ? 0 : selected;
        return;
    }
    if (calc->shift) {
        unsigned selected = calc->shift;
        calc->shift = 0;
        if (selected == 1 && key == 7) {
            calc->selecting_fix = 1;
            return;
        }
        if (key == GTO) {
            calc->hyperbolic = selected;
            return;
        }
        if (selected == 1) {
#if !defined(LE_NATIVE_MATH_PROBE) || defined(LE_RENODE_ONLY)
            if (key == 1)
                key = TO_RECTANGULAR;
            else if (key == 2)
                key = TO_HMS;
            else if (key == PLUS)
                key = PERMUTATION;
            else if (key == STO)
                key = FRACTIONAL_PART;
            else if (key == 0)
                key = FACTORIAL;
#endif
            if (key == TAN)
                key = ENTER_IMAGINARY;
            else if (key == MINUS)
                key = EXCHANGE_IMAGINARY;
            else if (key == COS)
                key = VIEW_IMAGINARY;
        }
        if (selected == 2) {
#if !defined(LE_NATIVE_MATH_PROBE) || defined(LE_RENODE_ONLY)
            if (key == 1)
                key = TO_POLAR;
            else if (key == 2)
                key = TO_HOURS;
            else if (key == PLUS)
                key = COMBINATION;
            else if (key == STO)
                key = INTEGER_PART;
#endif
            if (key == 4 || key == 5) {
                calc->complex_flag = key - 3;
                return;
            }
            if (key == BACKSPACE)
                key = CLEAR_X;
            else if (key == ENTER)
                key = LAST_X;
            else if (key == CHS)
                key = ABSOLUTE;
            if (key >= 7 && key <= 9) {
                calc->angle_mode = key - 7;
                return;
            }
            if (key >= SIN && key <= TAN)
                key += ASIN - SIN;
            if (key == E_TO_X)
                key = LN;
            else if (key == TEN_TO_X)
                key = LOG;
            else if (key == SQRT)
                key = SQUARE;
            else if (key == POWER)
                key = PERCENT;
            else if (key == RECIPROCAL)
                key = DELTA_PERCENT;
        }
    }
    if (calc->hyperbolic) {
        unsigned prefix = calc->hyperbolic;
        calc->hyperbolic = 0;
        if (key >= SIN && key <= TAN)
            key += prefix == 1 ? SINH - SIN : ASINH - SIN;
    }
    if (key < 10) {
        if (!calc->entering) {
            if (calc->lift)
                calculator_lift(calc);
            calc->entry = 0;
            if (calc->complex_mode && !calc->retain_imaginary_entry)
                calc->imaginary[0] = (Decimal){0, 0};
        }
        if (calc->entry <= (MANTISSA_LIMIT - 1 - key) / 10) {
            calc->entry = calc->entry * 10ULL + key;
            int64_t entered = (int64_t)calc->entry;
            calc->stack[0] = normalize(calc->stack[0].mantissa < 0 && calc->entering
                                       ? -entered : entered, 0, &calc->error);
        }
        calc->entering = 1;
        return;
    }
    int binary = key == PLUS || key == MINUS || key == MULTIPLY || key == DIVIDE ||
                 key == POWER || key == PERCENT || key == DELTA_PERCENT ||
                 key == ENTER_IMAGINARY || key == COMBINATION || key == PERMUTATION;
    if (key != ENTER && key != EXCHANGE && key != CLEAR_X && key != BACKSPACE && key != LAST_X &&
        (calc->stack[0].scale == MATRIX_DESCRIPTOR_SCALE ||
         (binary && calc->stack[1].scale == MATRIX_DESCRIPTOR_SCALE))) {
        calc->error = 1;
        return;
    }
    if (key == CHS) {
        calc->stack[0] = negate(calc->stack[0]);
        return;
    }
    if (key == BACKSPACE && calc->entering) {
        calc->entry /= 10;
        calc->stack[0] = normalize(calc->stack[0].mantissa < 0
                                   ? -(int64_t)calc->entry : (int64_t)calc->entry,
                                   0, &calc->error);
        return;
    }
    calc->entering = 0;
    if (key == VIEW_IMAGINARY) {
        calc->view_imaginary = calc->complex_mode;
        return;
    }
    if (key == CLEAR_X || key == BACKSPACE) {
        calc->stack[0] = (Decimal){0, 0};
        calc->lift = 0;
        calc->retain_imaginary_entry = 1;
        return;
    }
    if (key == LAST_X) {
        if (calc->lift)
            calculator_lift(calc);
        calc->stack[0] = calc->last_x;
        if (calc->complex_mode)
            calc->imaginary[0] = calc->last_imaginary;
        calc->lift = 1;
        calc->retain_imaginary_entry = 0;
        return;
    }
    unsigned previous_lift = calc->lift;
    calc->lift = key != ENTER;
    calc->retain_imaginary_entry = 0;
    if (key == ENTER_IMAGINARY || key == EXCHANGE_IMAGINARY) {
        calculator_enter_imaginary(calc, key == EXCHANGE_IMAGINARY);
        return;
    }
    if (calc->complex_mode && key != ENTER && key != EXCHANGE) {
        uint32_t previous_error = calc->error;
        calc->error = 0;
        calculator_math(calc, key);
        if (calc->error >= 2)
            calc->lift = previous_lift;
        if (!calc->error)
            calc->error = previous_error;
        return;
    }
    if (key == ENTER) {
        calculator_lift(calc);
        return;
    }
    if (key == EXCHANGE) {
        Decimal real = calc->stack[0];
        calc->stack[0] = calc->stack[1];
        calc->stack[1] = real;
        if (calc->complex_mode) {
            Decimal imag = calc->imaginary[0];
            calc->imaginary[0] = calc->imaginary[1];
            calc->imaginary[1] = imag;
        }
        return;
    }
    calculator_math(calc, key);
}
