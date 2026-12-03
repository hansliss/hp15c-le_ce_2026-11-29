#include "numerics.h"

static double absolute(double value)
{
    return value < 0 ? -value : value;
}

static int opposite_sign(double a, double b)
{
    return (a < 0) != (b < 0);
}

static double decade_unit(double magnitude)
{
    double unit = 1;
    if (!magnitude)
        return 0;
    while (magnitude >= 10) {
        magnitude /= 10;
        unit *= 10;
    }
    while (magnitude < 1) {
        magnitude *= 10;
        unit *= 0.1;
    }
    return unit;
}

static double perturb_guess(double guess)
{
    if (!guess)
        return 1e-6;
    double increment = decade_unit(absolute(guess)) * 1e-6;
    return guess < 0 ? guess - increment : guess + increment;
}

static void request_root_sample(NumericalRoot *work, double argument)
{
    if (work->result.evaluations == work->budget) {
        work->result.status = NUMERICAL_BUDGET_EXHAUSTED;
        return;
    }
    work->argument = argument;
    work->pending = 1;
}

void numerical_root_begin(NumericalRoot *work, double first, double second,
                          double xtol, double ftol, unsigned budget)
{
    *work = (NumericalRoot){
        .result = {.value = first, .alternate = second, .status = NUMERICAL_INVALID_INPUT},
        .second = second, .xtol = xtol, .ftol = ftol, .budget = budget,
    };
    if (!__builtin_isfinite(first) || !__builtin_isfinite(second) ||
        !(xtol > 0) || !__builtin_isfinite(xtol) ||
        !(ftol >= 0) || !__builtin_isfinite(ftol))
        return;
    if (first == second)
        first = perturb_guess(first);
    if (first != second && __builtin_isfinite(first))
        request_root_sample(work, first);
}

void numerical_root_submit(NumericalRoot *work, int success, double value)
{
    if (!work->pending)
        return;
    work->pending = 0;
    NumericalResult *result = &work->result;
    ++result->evaluations;
    if (!success || !__builtin_isfinite(value)) {
        result->status = NUMERICAL_FUNCTION_ERROR;
        return;
    }

    double x = work->argument;
    if (result->evaluations == 1) {
        work->first = x;
        work->fa = value;
    } else {
        if (result->evaluations > 2 &&
            (!opposite_sign(work->fa, work->fb) || opposite_sign(work->fb, value))) {
            work->first = work->second;
            work->fa = work->fb;
        }
        work->second = x;
        work->fb = value;
    }
    if (result->evaluations == 1 || absolute(value) < result->error) {
        result->value = x;
        result->error = absolute(value);
        result->residual = value;
    }
    if (result->evaluations > 1)
        result->alternate = result->value == work->second ? work->first : work->second;
    if (result->error <= work->ftol) {
        if (!result->residual)
            result->alternate = result->value;
        result->status = NUMERICAL_OK;
        return;
    }
    if (result->evaluations == 1) {
        request_root_sample(work, work->second);
        return;
    }

    double first = work->first, second = work->second;
    double fa = work->fa, fb = work->fb;
    double width = second - first;
    if (absolute(width) <= work->xtol) {
        result->status = NUMERICAL_NO_CONVERGENCE;
        return;
    }
    int bracketed = opposite_sign(fa, fb);
    double scale = absolute(fa) > absolute(fb) ? absolute(fa) : absolute(fb);
    double scaled_a = fa / scale, scaled_b = fb / scale;
    double fraction = scaled_a == scaled_b ? 2 : -scaled_b / (scaled_b - scaled_a);
    if (bracketed) {
        /* Keep the next point well inside the bracket even near a pole. */
        if (fraction > -0.1 || fraction < -0.9 || !__builtin_isfinite(fraction))
            fraction = -0.5;
    } else if (!__builtin_isfinite(fraction) || absolute(fraction) > 4) {
        fraction = fraction < 0 ? -4 : 4;
    }
    double next = second + fraction * width;
    if (bracketed && !__builtin_isfinite(next))
        next = 0.5 * first + 0.5 * second;
    if (!__builtin_isfinite(next) || next == first || next == second) {
        result->status = NUMERICAL_NO_CONVERGENCE;
        return;
    }
    request_root_sample(work, next);
}

#ifdef FEASIBILITY_BOARD
__attribute__((noinline))
#endif
NumericalResult numerical_root(NumericalFunction function, void *context,
                               double first, double second, double xtol,
                               double ftol, unsigned budget)
{
    NumericalRoot work;
    numerical_root_begin(&work, first, second, xtol, ftol, function ? budget : 0);
    if (!function)
        work.result.status = NUMERICAL_INVALID_INPUT;
    while (work.pending) {
        double value = 0;
        int success = function(context, work.argument, &value);
        numerical_root_submit(&work, success, value);
    }
    return work.result;
}

static double sample_uncertainty(const NumericalIntegral *work, double value)
{
    if (!work->significant)
        return 0;
    return (work->display_half_unit + 5e-10) * decade_unit(absolute(value));
}

static void request_sample(NumericalIntegral *work, double argument)
{
    if (work->result.evaluations == work->budget) {
        work->pending = 0;
        work->result.status = NUMERICAL_BUDGET_EXHAUSTED;
        return;
    }
    work->argument = argument;
    work->pending = 1;
}

/* The Jacobian of the cubic map vanishes at both endpoints. Only interior
 * dyadic points need an evaluation. */
static void request_pair(NumericalIntegral *work)
{
    double t = work->numerator * work->step;
    double square = t * t;
    work->offset = work->half * t * (1.5 - 0.5 * square);
    work->weight = 1.5 * (1 - square);
    work->right_sample = 0;
    request_sample(work, work->center - work->offset);
}

static void finish_level(NumericalIntegral *work)
{
    unsigned level = work->level;
    double step = work->step;
    double refined = 0.5 * work->previous[0] + step * work->sum;
    double factor = 4;
    double lower_order = refined;
    for (unsigned order = 0; order + 1 < level; ++order) {
        lower_order = refined;
        double extrapolated = refined + (refined - work->previous[order]) / (factor - 1);
        work->previous[order] = refined;
        refined = extrapolated;
        factor *= 4;
    }
    work->previous[level - 1] = refined;
    double estimate = work->half * refined;
    double error = absolute(work->half * (refined - lower_order));
    if (!__builtin_isfinite(estimate) || !__builtin_isfinite(error)) {
        work->result.status = NUMERICAL_NO_CONVERGENCE;
        return;
    }
    work->result.value = estimate;
    work->result.error = error;
    double tolerance = work->absolute_tolerance + work->relative_tolerance * absolute(estimate);
    if (work->significant) {
        work->propagated = 0.5 * work->propagated + step * work->uncertainty;
        /* Normalize the trapezoid weights so a constant band integrates
           to its exact width even at the coarsest refinement. */
        tolerance = absolute(work->half) * work->propagated / (1 - step * step / 4);
    } else if (work->display_half_unit) {
        tolerance = absolute(work->half) * (2 * work->display_half_unit) +
                    5e-10 * decade_unit(absolute(estimate));
    }
    if (work->display_half_unit) {
        work->result.sample_error = tolerance;
        if (tolerance > error)
            work->result.error = tolerance;
    }
    if (level >= (work->display_half_unit ? 3u : 5u) && error <= tolerance)
        return;
    if (level == NUMERICAL_INTEGRAL_MAX_LEVEL) {
        work->result.status = NUMERICAL_NO_CONVERGENCE;
        return;
    }
    work->level++;
    work->step *= 0.5;
    work->numerator = 1;
    work->sum = 0;
    work->uncertainty = 0;
    request_pair(work);
}

static void begin_integral(NumericalIntegral *work, double lower, double upper,
                           unsigned budget)
{
    if (!__builtin_isfinite(lower) || !__builtin_isfinite(upper))
        return;
    work->result.status = NUMERICAL_OK;
    if (lower == upper)
        return;
    work->half = 0.5 * upper - 0.5 * lower;
    work->center = lower + work->half;
    work->budget = budget;
    work->level = 1;
    work->step = 1;
    request_sample(work, work->center);
}

void numerical_integral_begin_display(NumericalIntegral *work, double lower, double upper,
                                      NumericalDisplayFormat format, unsigned digits,
                                      unsigned budget)
{
    *work = (NumericalIntegral){.result.status = NUMERICAL_INVALID_INPUT};
    if (digits > 9 || (format != NUMERICAL_FIX && format != NUMERICAL_SCI &&
                       format != NUMERICAL_ENG))
        return;
    work->display_half_unit = 0.5;
    work->significant = format != NUMERICAL_FIX;
    for (unsigned i = 0; i < digits; ++i)
        work->display_half_unit /= 10;
    begin_integral(work, lower, upper, budget);
}

void numerical_integral_submit(NumericalIntegral *work, int success, double value)
{
    if (!work->pending)
        return;
    work->pending = 0;
    ++work->result.evaluations;
    if (!success || !__builtin_isfinite(value)) {
        work->result.status = NUMERICAL_FUNCTION_ERROR;
        return;
    }
    if (work->level == 1) {
        work->sum = 1.5 * value;
        work->uncertainty = 1.5 * sample_uncertainty(work, value);
        finish_level(work);
    } else if (!work->right_sample) {
        work->left = value;
        work->right_sample = 1;
        request_sample(work, work->center + work->offset);
    } else {
        work->sum += work->weight * (work->left + value);
        work->uncertainty += work->weight * (sample_uncertainty(work, work->left) +
                                             sample_uncertainty(work, value));
        work->numerator += 2;
        if (work->numerator < (1u << (work->level - 1)))
            request_pair(work);
        else
            finish_level(work);
    }
}

static NumericalResult run_integral(NumericalIntegral *work, NumericalFunction function,
                                    void *context)
{
    while (work->pending) {
        double value = 0;
        int success = function(context, work->argument, &value);
        numerical_integral_submit(work, success, value);
    }
    return work->result;
}

NumericalResult numerical_integral(NumericalFunction function, void *context,
                                   double lower, double upper, double atol,
                                   double rtol, unsigned budget)
{
    if (!function || !(atol > 0) || !__builtin_isfinite(atol) ||
        !(rtol >= 0) || !__builtin_isfinite(rtol))
        return (NumericalResult){.status = NUMERICAL_INVALID_INPUT};
    NumericalIntegral work = {
        .result.status = NUMERICAL_INVALID_INPUT,
        .absolute_tolerance = atol,
        .relative_tolerance = rtol
    };
    begin_integral(&work, lower, upper, budget);
    return run_integral(&work, function, context);
}

#ifdef FEASIBILITY_BOARD
__attribute__((noinline))
#endif
NumericalResult numerical_integral_display(NumericalFunction function, void *context,
                                           double lower, double upper,
                                           NumericalDisplayFormat format, unsigned digits,
                                           unsigned budget)
{
    if (!function)
        return (NumericalResult){.status = NUMERICAL_INVALID_INPUT};
    NumericalIntegral work;
    numerical_integral_begin_display(&work, lower, upper, format, digits, budget);
    return run_integral(&work, function, context);
}
