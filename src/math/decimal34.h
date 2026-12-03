#ifndef HP15C_FEASIBILITY_DECIMAL34_H
#define HP15C_FEASIBILITY_DECIMAL34_H

#include <stdbool.h>
#include <stdint.h>

enum { D34_DIGITS = 34, D34_PACKED_BYTES = 16 };

/* Digits run from most to least significant. Exponent is scientific. */
typedef struct {
    uint8_t digit[D34_DIGITS];
    int16_t exponent;
    uint8_t negative;
} Decimal34;

typedef struct {
    uint8_t bytes[D34_PACKED_BYTES];
} Decimal34Stored;

enum { D34_OK, D34_OVERFLOW, D34_DOMAIN, D34_PHASE_LIMIT };
typedef enum { D34_CLASSIC = 10, D34_EXTENDED = D34_DIGITS } D34Precision;

/* Inputs are normalized and already rounded to the active precision.
 * Storage probes use the wide encoding in either arithmetic mode. */

int d34_compare(const Decimal34 *a, const Decimal34 *b);
unsigned d34_add(Decimal34 *out, const Decimal34 *a, const Decimal34 *b, D34Precision precision);
unsigned d34_multiply(Decimal34 *out, const Decimal34 *a, const Decimal34 *b, D34Precision precision);
unsigned d34_divide(Decimal34 *out, const Decimal34 *a, const Decimal34 *b, D34Precision precision);
unsigned d34_sqrt(Decimal34 *out, const Decimal34 *a, D34Precision precision);
unsigned d34_dot(Decimal34 *out, const Decimal34 *a, const Decimal34 *b, unsigned count, D34Precision precision);
typedef void (*D34ReadValue)(const void *context, unsigned index, Decimal34 *value);
unsigned d34_product_read(Decimal34 *out, D34ReadValue read, const void *context, unsigned count);

typedef void (*D34ReadPair)(const void *context, unsigned index, Decimal34 *a, Decimal34 *b);
/* Internal exact accumulator used by guarded statistics as well as matrix products. */
enum { D34_DOT_DIGITS = 4 * 99 + 2 * D34_DIGITS + 11,
       D34_DOT_LOWEST = -2 * (99 + D34_DIGITS - 1) };
bool d34_dot_digits(uint8_t sum[D34_DOT_DIGITS], D34ReadPair read,
                    const void *context, unsigned count);

unsigned d34_dot_divide_read(Decimal34 *out, D34ReadPair read, const void *context,
                             unsigned count, const Decimal34 *divisor);
unsigned d34_sqrt_dot_read(Decimal34 *out, D34ReadPair read, const void *context, unsigned count);

typedef struct { Decimal34 real, imag; } D34Complex;
typedef enum {
    D34_C_ADD, D34_C_SUBTRACT, D34_C_MULTIPLY, D34_C_DIVIDE, D34_C_SQRT, D34_C_ABS,
    D34_C_EXP, D34_C_EXP10, D34_C_LN, D34_C_LOG10, D34_C_POWER,
    D34_C_SIN, D34_C_COS, D34_C_TAN, D34_C_ASIN, D34_C_ACOS, D34_C_ATAN,
    D34_C_SINH, D34_C_COSH, D34_C_TANH, D34_C_ASINH, D34_C_ACOSH, D34_C_ATANH
} D34ComplexOp;
unsigned d34_complex(D34Complex *out, const D34Complex *a, const D34Complex *b, D34ComplexOp operation);

typedef struct {
    Decimal34Stored value, other, residual;
    unsigned status;
} WideNumericalResult;
typedef bool (*WideNumericalFunction)(void *context, const Decimal34Stored *x, Decimal34Stored *value);
void d34_solve(WideNumericalResult *result, WideNumericalFunction evaluate, void *context,
               const Decimal34Stored *first, const Decimal34Stored *second);
void d34_integrate(WideNumericalResult *result, WideNumericalFunction evaluate, void *context,
                   const Decimal34Stored *lower, const Decimal34Stored *upper,
                   unsigned format, unsigned digits);

typedef enum { D34_MEAN, D34_STDDEV, D34_REGRESSION, D34_ESTIMATE } D34Statistics;
unsigned d34_statistics(Decimal34 *x, Decimal34 *y, const Decimal34 sums[6],
                        const Decimal34 *sample, D34Statistics operation);

unsigned d34_dot_read(Decimal34 *out, D34ReadPair read, const void *context,
                      unsigned count, D34Precision precision);

unsigned d34_factorial(Decimal34 *out, const Decimal34 *input);
unsigned d34_counting(Decimal34 *out, const Decimal34 *n, const Decimal34 *k, bool combination);

unsigned d34_delta_percent(Decimal34 *out, const Decimal34 *base, const Decimal34 *value);

unsigned d34_power(Decimal34 *out, const Decimal34 *base, const Decimal34 *exponent);
unsigned d34_exp(Decimal34 *out, const Decimal34 *value);
unsigned d34_exp10(Decimal34 *out, const Decimal34 *value);
unsigned d34_ln(Decimal34 *out, const Decimal34 *value);
unsigned d34_log10(Decimal34 *out, const Decimal34 *value);

typedef enum { D34_SIN, D34_COS, D34_TAN } D34Circular;
/* A quadrant is 90 degrees, 100 grads, or pi/2 radians (units = 0). */
unsigned d34_circular(Decimal34 *out, const Decimal34 *value,
                      D34Circular operation, unsigned quadrant_units);

unsigned d34_inverse_circular(Decimal34 *out, const Decimal34 *value,
                              D34Circular operation, unsigned quadrant_units);

unsigned d34_hyperbolic(Decimal34 *out, const Decimal34 *value, D34Circular operation);

unsigned d34_inverse_hyperbolic(Decimal34 *out, const Decimal34 *value, D34Circular operation);

unsigned d34_coordinates(Decimal34 *x_out, Decimal34 *y_out, const Decimal34 *x,
                         const Decimal34 *y, unsigned quadrant_units, bool rectangular);

unsigned d34_convert_hours(Decimal34 *out, const Decimal34 *value, bool to_hms);
unsigned d34_convert_angle(Decimal34 *out, const Decimal34 *value, bool to_radians);

void d34_pack(Decimal34Stored *out, const Decimal34 *value, unsigned pivot);
unsigned d34_unpack(Decimal34 *out, const Decimal34Stored *stored);

#endif
