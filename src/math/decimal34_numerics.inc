/* These controllers reuse the secant/bracket and cubic-map Romberg
 * algorithms in numerics.c. Only callback arguments and final results
 * cross the calculator's 34-digit storage boundary. */
typedef struct {
    Decimal34Stored x[2], f[2];
    Decimal34 scale;
    int guess_exponent;
    unsigned samples;
} WideRoot;

static GuardDecimal unpack_guard(const Decimal34Stored *stored)
{
    Decimal34 value;
    d34_unpack(&value, stored);
    return value.digit[0] ? widen(&value) : (GuardDecimal){0};
}

static bool pack_guard(Decimal34Stored *out, const GuardDecimal *value)
{
    Decimal34 rounded;
    if (narrow(&rounded, value) == D34_OVERFLOW)
        return false;
    d34_pack(out, &rounded, 0);
    return true;
}

static void guard_subtract(GuardDecimal *out, const GuardDecimal *a, GuardDecimal b)
{
    negate_nonzero(&b);
    guard_add(out, a, &b, GUARD_PRECISION);
}

static bool same_stored(const Decimal34Stored *a, const Decimal34Stored *b)
{
    unsigned coefficient = a->bytes[14] & 1;
    for (unsigned i = 0; i < 14; ++i) {
        if (a->bytes[i] != b->bytes[i])
            return false;
        coefficient |= a->bytes[i];
    }
    if ((a->bytes[14] ^ b->bytes[14]) & 1)
        return false;
    return !coefficient || (a->bytes[14] == b->bytes[14] &&
                           !((a->bytes[15] ^ b->bytes[15]) & 3));
}

static bool root_argument(WideRoot *root, Decimal34Stored *next)
{
    GuardDecimal a = unpack_guard(&root->x[0]), b = unpack_guard(&root->x[1]);
    GuardDecimal fa = unpack_guard(&root->f[0]), fb = unpack_guard(&root->f[1]);
    GuardDecimal width, fraction, delta;
    guard_subtract(&width, &b, a);
    guard_subtract(&delta, &fa, fb);
    bool bracket = fa.negative != fb.negative;
    if (!delta.digit[0])
        fraction = integer(2);
    else
        guard_divide(&fraction, &fb, &delta, GUARD_PRECISION);
    if (bracket) {
        const GuardDecimal low = {.digit = {9}, .exponent = -1, .negative = 1};
        const GuardDecimal high = {.digit = {1}, .exponent = -1, .negative = 1};
        if (guard_compare(&fraction, &low) < 0 || guard_compare(&fraction, &high) > 0)
            fraction = (GuardDecimal){.digit = {5}, .exponent = -1, .negative = 1};
    } else {
        const GuardDecimal four = {.digit = {4}};
        bool negative = fraction.negative;
        fraction.negative = false;
        if (guard_compare(&fraction, &four) > 0)
            fraction = four;
        fraction.negative = negative;
    }
    guard_multiply(&delta, &width, &fraction, GUARD_PRECISION);
    guard_add(&delta, &b, &delta, GUARD_PRECISION);
    return pack_guard(next, &delta) &&
           !same_stored(next, &root->x[0]) && !same_stored(next, &root->x[1]);
}

static bool root_positions_close(const WideRoot *root, const Decimal34Stored *best)
{
    GuardDecimal a = unpack_guard(&root->x[0]), b = unpack_guard(&root->x[1]), width;
    guard_subtract(&width, &a, b);
    GuardDecimal x = unpack_guard(best);
    int exponent = x.digit[0] && x.exponent > root->guess_exponent ? x.exponent : root->guess_exponent;
    int place = exponent - (D34_DIGITS - 1);
    return !width.digit[0] || width.exponent < place ||
           (width.exponent == place && width.digit[0] <= 2);
}

static bool root_accept(WideRoot *root, WideNumericalResult *result,
                        const Decimal34Stored *x, const Decimal34Stored *sample)
{
    Decimal34 value, best, left, right;
    d34_unpack(&value, sample);
    if (root->samples == 0) {
        root->scale = value;
        root->x[0] = *x;
        root->f[0] = *sample;
        Decimal34 guess;
        d34_unpack(&guess, x);
        root->guess_exponent = guess.digit[0] ? guess.exponent : -99;
    } else {
        d34_unpack(&left, &root->f[0]);
        d34_unpack(&right, &root->f[1]);
        if (root->samples == 1) {
            value.negative = root->scale.negative = false;
            if (d34_compare(&value, &root->scale) < 0)
                root->scale = value;
            Decimal34 guess;
            d34_unpack(&guess, x);
            if (guess.digit[0] && guess.exponent > root->guess_exponent)
                root->guess_exponent = guess.exponent;
        } else if (left.negative == right.negative || right.negative != value.negative) {
            root->x[0] = root->x[1];
            root->f[0] = root->f[1];
        }
        root->x[1] = *x;
        root->f[1] = *sample;
    }
    ++root->samples;
    d34_unpack(&best, &result->residual);
    best.negative = value.negative = false;
    if (root->samples == 1 || d34_compare(&value, &best) < 0) {
        result->value = *x;
        result->residual = *sample;
        best = value;
    }
    if (!best.digit[0]) {
        result->other = result->value;
        return true;
    }
    if (root->samples < 2)
        return false;
    result->other = same_stored(&result->value, &root->x[1]) ? root->x[0] : root->x[1];
    /* Demand both positional and residual convergence. A narrowing bracket
     * alone accepts discontinuities, and small residuals alone accept asymptotes. */
    root->scale.exponent -= D34_DIGITS - 2;
    bool converged = d34_compare(&best, &root->scale) <= 0;
    root->scale.exponent += D34_DIGITS - 2;
    return converged && root_positions_close(root, &result->value);
}

static void perturb_root_guess(Decimal34Stored *first)
{
    GuardDecimal x = unpack_guard(first);
    GuardDecimal step = {.digit = {1}, .exponent = x.exponent - 6, .negative = x.negative};
    if (step.exponent < -99)
        step.exponent = -99;
    GuardDecimal next;
    guard_add(&next, &x, &step, GUARD_PRECISION);
    if (!pack_guard(first, &next)) {
        guard_subtract(&next, &x, step);
        pack_guard(first, &next);
    }
}

void d34_solve(WideNumericalResult *result, WideNumericalFunction evaluate, void *context,
               const Decimal34Stored *first, const Decimal34Stored *second)
{
    *result = (WideNumericalResult){.value = *first, .other = *second};
    WideRoot root = {0};
    Decimal34Stored x = *first, sample;
    if (same_stored(first, second))
        perturb_root_guess(&x);
    for (unsigned i = 0; i < 256; ++i) {
        if (!evaluate(context, &x, &sample)) {
            result->status = NUMERICAL_FUNCTION_ERROR;
            return;
        }
        if (root_accept(&root, result, &x, &sample))
            return;
        if (i == 0)
            x = *second;
        else if (!root_argument(&root, &x)) {
            result->status = NUMERICAL_NO_CONVERGENCE;
            return;
        }
    }
    result->status = NUMERICAL_BUDGET_EXHAUSTED;
}

/* Nine complete levels use 511 interior samples. Keep only the previous
 * extrapolation row and combine the next level as each pair returns. */
enum { WIDE_INTEGRAL_LEVELS = 9 };
typedef struct {
    uint8_t bcd[GUARD_DIGITS / 2];
    uint8_t negative;
    int16_t exponent;
} QuadratureCell;

typedef struct {
    QuadratureCell previous[WIDE_INTEGRAL_LEVELS];
    GuardDecimal half, center, sum, band, propagated;
    unsigned format, digits;
} WideIntegral;

static void write_quadrature(QuadratureCell *cell, const GuardDecimal *value)
{
    for (unsigned i = 0; i < GUARD_DIGITS / 2; ++i)
        cell->bcd[i] = (value->digit[2 * i] << 4) | value->digit[2 * i + 1];
    cell->exponent = value->exponent;
    cell->negative = value->negative;
}

static void read_quadrature(GuardDecimal *value, const QuadratureCell *cell)
{
    for (unsigned i = 0; i < GUARD_DIGITS / 2; ++i) {
        value->digit[2 * i] = cell->bcd[i] >> 4;
        value->digit[2 * i + 1] = cell->bcd[i] & 15;
    }
    value->exponent = cell->exponent;
    value->negative = cell->negative;
}

static void integral_geometry(WideIntegral *work, const Decimal34Stored *lower,
                              const Decimal34Stored *upper)
{
    GuardDecimal a = unpack_guard(lower), b = unpack_guard(upper);
    guard_subtract(&work->half, &b, a);
    divide_small(&work->half, 2);
    guard_add(&work->center, &a, &work->half, GUARD_PRECISION);
}

static void integral_pair(const WideIntegral *work, unsigned numerator, unsigned denominator,
                          Decimal34Stored *left, Decimal34Stored *right, GuardDecimal *weight)
{
    GuardDecimal t = integer(numerator), square, offset, argument;
    divide_small(&t, denominator);
    guard_multiply(&square, &t, &t, GUARD_PRECISION);
    const GuardDecimal three = {.digit = {3}};
    guard_subtract(&offset, &three, square);
    divide_small(&offset, 2);
    guard_multiply(&offset, &offset, &t, GUARD_PRECISION);
    guard_multiply(&offset, &offset, &work->half, GUARD_PRECISION);
    guard_subtract(&argument, &work->center, offset);
    pack_guard(left, &argument);
    guard_add(&argument, &work->center, &offset, GUARD_PRECISION);
    pack_guard(right, &argument);
    guard_subtract(weight, &one, square);
    const GuardDecimal one_half = {.digit = {1, 5}};
    guard_multiply(weight, weight, &one_half, GUARD_PRECISION);
}

static void accumulate_integral(WideIntegral *work, const Decimal34Stored *left,
                                const Decimal34Stored *right, const GuardDecimal *weight)
{
    GuardDecimal a = unpack_guard(left), b = unpack_guard(right), term;
    guard_add(&term, &a, &b, GUARD_PRECISION);
    guard_multiply(&term, &term, weight, GUARD_PRECISION);
    guard_add(&work->sum, &work->sum, &term, GUARD_PRECISION);
    if (work->format != NUMERICAL_FIX) {
        a = (GuardDecimal){.digit = {a.digit[0] != 0}, .exponent = a.exponent};
        b = (GuardDecimal){.digit = {b.digit[0] != 0}, .exponent = b.exponent};
        guard_add(&term, &a, &b, GUARD_PRECISION);
        guard_multiply(&term, &term, weight, GUARD_PRECISION);
        guard_add(&work->band, &work->band, &term, GUARD_PRECISION);
    }
}

static bool integral_level(WideIntegral *work, WideNumericalResult *result,
                           unsigned level, unsigned denominator)
{
    GuardDecimal refined = work->sum, lower_order, term;
    divide_small(&refined, denominator);
    if (level) {
        read_quadrature(&term, &work->previous[0]);
        divide_small(&term, 2);
        guard_add(&refined, &refined, &term, GUARD_PRECISION);
    }
    lower_order = refined;
    unsigned factor = 4;
    for (unsigned order = 0; order < level; ++order) {
        lower_order = refined;
        GuardDecimal previous;
        read_quadrature(&previous, &work->previous[order]);
        guard_subtract(&term, &refined, previous);
        divide_small(&term, factor - 1);
        write_quadrature(&work->previous[order], &refined);
        guard_add(&refined, &refined, &term, GUARD_PRECISION);
        factor *= 4;
    }
    write_quadrature(&work->previous[level], &refined);

    GuardDecimal estimate, error, tolerance = {.digit = {5}, .exponent = -1 - (int)work->digits};
    guard_multiply(&estimate, &refined, &work->half, GUARD_PRECISION);
    guard_subtract(&error, &refined, lower_order);
    guard_multiply(&error, &error, &work->half, GUARD_PRECISION);
    error.negative = false;
    if (work->format == NUMERICAL_FIX) {
        guard_add(&tolerance, &tolerance, &tolerance, GUARD_PRECISION);
        guard_multiply(&tolerance, &tolerance, &work->half, GUARD_PRECISION);
        /* Include the roundoff floor of the stored estimate. */
        term = (GuardDecimal){.digit = {estimate.digit[0] ? 5 : 0},
                              .exponent = estimate.exponent - D34_DIGITS};
        tolerance.negative = false;
        guard_add(&tolerance, &tolerance, &term, GUARD_PRECISION);
    } else {
        divide_small(&work->band, denominator);
        divide_small(&work->propagated, 2);
        guard_add(&work->propagated, &work->propagated, &work->band, GUARD_PRECISION);
        guard_multiply(&tolerance, &tolerance, &work->propagated, GUARD_PRECISION);
        guard_multiply(&tolerance, &tolerance, &work->half, GUARD_PRECISION);
        term = (GuardDecimal){.digit = {1}};
        divide_small(&term, 4 * denominator * denominator);
        guard_subtract(&term, &one, term);
        guard_divide(&tolerance, &tolerance, &term, GUARD_PRECISION);
        tolerance.negative = false;
    }
    bool acceptable = guard_compare(&error, &tolerance) <= 0;
    if (level < 2 || !acceptable)
        return false;
    if (!pack_guard(&result->value, &estimate) || !pack_guard(&result->other, &tolerance)) {
        result->status = NUMERICAL_NO_CONVERGENCE;
    }
    return true;
}

void d34_integrate(WideNumericalResult *result, WideNumericalFunction evaluate, void *context,
                   const Decimal34Stored *lower, const Decimal34Stored *upper,
                   unsigned format, unsigned digits)
{
    *result = (WideNumericalResult){0};
    if (same_stored(lower, upper))
        return;
    WideIntegral work = {.format = format, .digits = digits};
    integral_geometry(&work, lower, upper);
    Decimal34Stored x, y, left, right;
    const Decimal34Stored zero = {{0}};
    const GuardDecimal middle_weight = {.digit = {1, 5}};
    pack_guard(&x, &work.center);
    if (!evaluate(context, &x, &left)) {
        result->status = NUMERICAL_FUNCTION_ERROR;
        return;
    }
    accumulate_integral(&work, &left, &zero, &middle_weight);
    if (integral_level(&work, result, 0, 1))
        return;
    for (unsigned level = 1; level < WIDE_INTEGRAL_LEVELS; ++level) {
        unsigned denominator = 1u << level;
        work.sum = work.band = (GuardDecimal){0};
        for (unsigned numerator = 1; numerator < denominator; numerator += 2) {
            GuardDecimal weight;
            integral_pair(&work, numerator, denominator, &x, &y, &weight);
            if (!evaluate(context, &x, &left) || !evaluate(context, &y, &right)) {
                result->status = NUMERICAL_FUNCTION_ERROR;
                return;
            }
            accumulate_integral(&work, &left, &right, &weight);
        }
        if (integral_level(&work, result, level, denominator))
            return;
    }
    result->status = NUMERICAL_BUDGET_EXHAUSTED;
}
