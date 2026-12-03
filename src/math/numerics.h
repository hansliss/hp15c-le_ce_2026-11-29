#ifndef HP15C_NATIVE_NUMERICS_H
#define HP15C_NATIVE_NUMERICS_H

/* Return nonzero after evaluating the user function. The context can retain
 * execution state across calls. The driver never calls it past the budget. */
typedef int (*NumericalFunction)(void *context, double argument, double *value);

typedef enum {
    NUMERICAL_OK,
    NUMERICAL_INVALID_INPUT,
    NUMERICAL_FUNCTION_ERROR,
    NUMERICAL_NO_CONVERGENCE,
    NUMERICAL_BUDGET_EXHAUSTED
} NumericalStatus;

typedef struct {
    double value;
    double error;
    unsigned evaluations;
    NumericalStatus status;
    /* Root-only outputs. An exact root is returned in both candidates. */
    double alternate;
    double residual;
    /* Integrated estimate of uncertainty in the displayed samples. */
    double sample_error;
} NumericalResult;

/* Submit one function value for each pending argument. */
typedef struct {
    NumericalResult result;
    double argument;
    double first, second, fa, fb;
    double xtol, ftol;
    unsigned budget;
    int pending;
} NumericalRoot;

void numerical_root_begin(NumericalRoot *work, double first, double second,
                          double xtol, double ftol, unsigned budget);
void numerical_root_submit(NumericalRoot *work, int success, double value);

typedef enum {
    NUMERICAL_FIX,
    NUMERICAL_SCI,
    NUMERICAL_ENG
} NumericalDisplayFormat;

enum { NUMERICAL_INTEGRAL_MAX_LEVEL = 20 };

/* Caller-owned state for running the integrand in a separate program loop.
 * While pending is set, evaluate argument once and pass the result to submit.
 * When pending clears, result is final. */
typedef struct {
    NumericalResult result;
    double argument;
    int pending;
    double center, half, step;
    double absolute_tolerance, relative_tolerance, display_half_unit;
    double previous[NUMERICAL_INTEGRAL_MAX_LEVEL];
    double propagated, sum, uncertainty;
    double left, weight, offset;
    unsigned budget, level, numerator;
    int significant, right_sample;
} NumericalIntegral;

void numerical_integral_begin_display(NumericalIntegral *work, double lower, double upper,
                                      NumericalDisplayFormat format, unsigned digits,
                                      unsigned budget);
void numerical_integral_submit(NumericalIntegral *work, int success, double value);

NumericalResult numerical_root(NumericalFunction function, void *context,
                               double first, double second, double x_tolerance,
                               double f_tolerance, unsigned budget);
NumericalResult numerical_integral(NumericalFunction function, void *context,
                                   double lower, double upper, double absolute_tolerance,
                                   double relative_tolerance, unsigned budget);
NumericalResult numerical_integral_display(NumericalFunction function, void *context,
                                           double lower, double upper,
                                           NumericalDisplayFormat format, unsigned digits,
                                           unsigned budget);

#endif
