#ifndef HP15C_NATIVE_CORE_H
#define HP15C_NATIVE_CORE_H

#include <stdint.h>

/* A nonzero value has ten mantissa digits and value mantissa * 10^scale. */
typedef struct {
    int64_t mantissa;
    int32_t scale;
} Decimal;

enum { CALCULATOR_WORKSPACE_ERROR = 4 };

typedef struct {
    Decimal stack[4]; /* X, Y, Z, T */
    Decimal last_x;
    Decimal imaginary[4];
    Decimal last_imaginary;
    uint64_t entry;
    uint32_t entering;
    uint32_t lift;
    uint32_t error;
    uint8_t fix_digits;
    uint8_t shift;
    uint8_t selecting_fix;
    uint8_t angle_mode;
    uint8_t hyperbolic;
    uint8_t complex_mode;
    uint8_t complex_flag;
    uint8_t retain_imaginary_entry;
    uint8_t view_imaginary;
} Calculator;

enum {
    ENTER = 10, PLUS, MINUS, EXCHANGE, SQRT, SHIFT, MULTIPLY, DIVIDE,
    LN, SHIFT_G, E_TO_X, LOG, TEN_TO_X, SQUARE, POWER, RECIPROCAL,
    PERCENT, DELTA_PERCENT, GTO, SIN, COS, TAN, ASIN, ACOS, ATAN,
    SINH, COSH, TANH, ASINH, ACOSH, ATANH, CHS, BACKSPACE, ENTER_IMAGINARY, EXCHANGE_IMAGINARY,
    VIEW_IMAGINARY, CLEAR_X, LAST_X, ABSOLUTE, STO, RCL, EEX, TO_RECTANGULAR, TO_POLAR,
    TO_HMS, TO_HOURS, COMBINATION, PERMUTATION, INTEGER_PART, FRACTIONAL_PART, FACTORIAL,
    TO_RADIANS, TO_DEGREES, INVALID_KEY
};

enum { DEG, RAD, GRAD };
/* Outside the range of numeric scales. The mantissa identifies A through E. */
enum { MATRIX_DESCRIPTOR_SCALE = 127 };

Decimal calculator_display(const Calculator *calc, int held);
Decimal decimal_add(Decimal a, Decimal b, uint32_t *error);
Decimal decimal_multiply(Decimal a, Decimal b, uint32_t *error);
/* Working LU values may have 13 mantissa digits and an extended exponent.
 * The right operand of a product is a ten-digit stored value. */
Decimal decimal_lu_product(Decimal a, Decimal b);
Decimal decimal_lu_subtract(Decimal entry, Decimal product);
Decimal decimal_lu_store(Decimal value, uint32_t *error);
Decimal decimal_lu_divide(Decimal numerator, Decimal pivot, uint32_t *error);
Decimal decimal_divide(Decimal a, Decimal b, uint32_t *error);
Decimal decimal_round(Decimal value, int scale, uint32_t *error);
Decimal decimal_from_scaled_integer(int64_t value, int scale, uint32_t *error);
double decimal_working_sqrt(double value);
Decimal decimal_dot(const Decimal *left, const Decimal *right, unsigned count,
                    unsigned left_stride, unsigned right_stride, uint32_t *error);
Decimal decimal_residual(const Decimal *row, const Decimal *solution, unsigned count,
                         Decimal rhs);
Decimal decimal_rounded_residual(const Decimal *left, const Decimal *right, unsigned count,
                                 unsigned right_stride, Decimal rhs, uint32_t *error);
Decimal decimal_euclidean_norm(const Decimal *values, unsigned count, uint32_t *error);
Decimal decimal_absolute_sum(const Decimal *values, unsigned count, uint32_t *error);
/* Read a stored Decimal by index. The norm may read an element more than once. */
typedef Decimal (*DecimalReader)(const void *source, unsigned index);
/* A nonnull residual supplies the stored value from which to subtract the dot. */
Decimal decimal_dot_read(DecimalReader read, const void *left, const void *right,
                         unsigned count, unsigned left_stride, unsigned right_stride,
                         const Decimal *residual, uint32_t *error);
Decimal decimal_euclidean_norm_read(DecimalReader read, const void *source,
                                    unsigned count, uint32_t *error);
Decimal decimal_absolute_sum_read(DecimalReader read, const void *source,
                                  unsigned count, uint32_t *error);
#ifdef LE_RENODE_ONLY
unsigned le_native_work_on_stack(unsigned (*evaluate)(void *), void *inputs);
#endif
/* Exact permutation expansion supports orders zero through eight. */
Decimal decimal_determinant_unrounded(DecimalReader read, const void *source, unsigned order);
Decimal decimal_determinant_read(DecimalReader read, const void *source, unsigned order,
                                 int *nonzero, uint32_t *error);
Decimal decimal_determinant(const Decimal *square, unsigned order, int *nonzero, uint32_t *error);
double decimal_to_working(Decimal value);
Decimal decimal_from_working(double value, int scale, uint32_t *error);
void calculator_set_complex_mode(Calculator *calc, int enabled);
void calculator_enter_imaginary(Calculator *calc, int exchange);
void calculator_lift(Calculator *calc);
void calculator_key(Calculator *calc, unsigned key);
/* Execute a decoded math operation on numeric stack operands. */
void calculator_math(Calculator *calc, unsigned key);
void calculator_real_math(Calculator *calc, unsigned key);

#endif
