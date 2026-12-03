#include "matrix.h"
#include <float.h>

enum {
    DIMENSION = 1, RECALL_DIMENSIONS, MATRIX_COMMAND, STORE, RECALL,
    STACK_STORE, STACK_RECALL, FILL, DESCRIPTOR, SELECT_RESULT
};

enum { SINGULAR = 2, BAD_INDEX = 3, NO_MEMORY = 10, INVALID_DATA = 1, BAD_ARGUMENT = 11 };

static const Decimal zero = {0, 0};
static const Decimal one = {1000000000, -9};

void matrix_init(MatrixMemory *memory)
{
    for (unsigned i = 0; i < MATRIX_COUNT; ++i) {
        memory->dimensions[i] = (MatrixDimensions){0, 0};
        memory->factored[i] = 0;
    }
    for (unsigned i = 0; i < 10; ++i)
        memory->registers[i] = zero;
    for (unsigned i = 0; i < MATRIX_CAPACITY; ++i) {
        memory->factors[i] = 0;
        memory->original[i] = zero;
    }
    memory->prefix = memory->user = memory->result = 0;
}

static Decimal descriptor(unsigned matrix)
{
    return (Decimal){matrix, MATRIX_DESCRIPTOR_SCALE};
}

static unsigned count(MatrixDimensions dimensions)
{
    return (unsigned)dimensions.rows * dimensions.columns;
}

static unsigned offset(const MatrixMemory *memory, unsigned matrix)
{
    unsigned first = 0;
    for (unsigned i = 0; i < matrix; ++i)
        first += count(memory->dimensions[i]);
    return first;
}

static int resize(MatrixMemory *memory, unsigned matrix, unsigned rows, unsigned columns)
{
    unsigned first = offset(memory, matrix);
    unsigned total = offset(memory, MATRIX_COUNT);
    unsigned old = count(memory->dimensions[matrix]);
    unsigned size = rows * columns;
    if (total - old + size > MATRIX_CAPACITY)
        return 0;
    if (size > old) {
        for (unsigned i = total; i > first + old; --i) {
            memory->elements[i - 1 + size - old] = memory->elements[i - 1];
            memory->factors[i - 1 + size - old] = memory->factors[i - 1];
            memory->original[i - 1 + size - old] = memory->original[i - 1];
        }
        for (unsigned i = first + old; i < first + size; ++i) {
            memory->elements[i] = zero;
            memory->factors[i] = 0;
            memory->original[i] = zero;
        }
    } else if (size < old) {
        for (unsigned i = first + old; i < total; ++i) {
            memory->elements[i - (old - size)] = memory->elements[i];
            memory->factors[i - (old - size)] = memory->factors[i];
            memory->original[i - (old - size)] = memory->original[i];
        }
    }
    memory->factored[matrix] = 0;
    memory->dimensions[matrix] = rows && columns ? (MatrixDimensions){rows, columns}
                                                  : (MatrixDimensions){0, 0};
    return 1;
}

static Decimal number(unsigned value)
{
    if (!value)
        return zero;
    return value < 10 ? (Decimal){(int64_t)value * 1000000000, -9}
                      : (Decimal){(int64_t)value * 100000000, -8};
}

static int64_t index_unit(int scale)
{
    return scale == -9 ? 1000000000 : scale == -7 ? 10000000 : 100000000;
}

int matrix_index_value(Decimal value)
{
    if (value.scale == MATRIX_DESCRIPTOR_SCALE)
        return -1;
    if (!value.mantissa || value.scale < -9)
        return 0;
    if (value.scale > -8)
        return -1;
    int64_t digits = value.mantissa < 0 ? -value.mantissa : value.mantissa;
    return digits / index_unit(value.scale);
}

Decimal matrix_updated_index(Decimal previous, unsigned index)
{
    /* Nut changes the integer part of the magnitude and keeps the fraction.
       An integral index that wraps is reset to positive one. */
    int scale = previous.scale;
    int64_t unit = index_unit(scale);
    int64_t digits = previous.mantissa < 0 ? -previous.mantissa : previous.mantissa;
    int64_t fraction = digits % unit;
    if (index == 1 && !fraction)
        return one;
    digits = index * unit + fraction;
    if (digits >= INT64_C(10000000000)) {
        digits = (digits + 5) / 10;
        ++scale;
    } else {
        while (digits && digits < INT64_C(1000000000)) {
            digits *= 10;
            --scale;
        }
    }
    return (Decimal){previous.mantissa < 0 ? -digits : digits, scale};
}

static void push(Calculator *calc, Decimal value)
{
    if (calc->lift)
        calculator_lift(calc);
    calc->stack[0] = value;
    if (calc->complex_mode)
        calc->imaginary[0] = zero;
    calc->lift = 1;
}

static void drop(Calculator *calc)
{
    for (unsigned i = 0; i < 3; ++i) {
        calc->stack[i] = calc->stack[i + 1];
        if (calc->complex_mode)
            calc->imaginary[i] = calc->imaginary[i + 1];
    }
}

static void binary_result(Calculator *calc, unsigned matrix)
{
    calc->last_x = calc->stack[0];
    if (calc->complex_mode)
        calc->last_imaginary = calc->imaginary[0];
    drop(calc);
    calc->lift = 0;
    push(calc, descriptor(matrix));
    calc->retain_imaginary_entry = 0;
}

static double absolute(double value)
{
    return value < 0 ? -value : value;
}

int matrix_factor_read(double *lu, DecimalReader read, const void *source,
                       unsigned n, uint8_t *pivots, void (*service)(void))
{
    double scales[MATRIX_RETAINED_MAX_ORDER];
    if (!n || n > MATRIX_RETAINED_MAX_ORDER)
        return 0;
    for (unsigned i = 0; i < n; ++i) {
        if (service)
            service();
        scales[i] = 0;
        for (unsigned j = 0; j < n; ++j) {
            double value = decimal_to_working(read(source, i * n + j));
            lu[i * n + j] = value;
            if (absolute(value) > scales[i])
                scales[i] = absolute(value);
        }
        if (!scales[i])
            return MATRIX_FACTOR_ZERO_ROW;
    }

    for (unsigned k = 0; k < n; ++k) {
        if (service)
            service();
        unsigned pivot = k;
        double best = 0;
        for (unsigned i = k; i < n; ++i) {
            double relative = absolute(lu[i * n + k]) / scales[i];
            if (relative >= best) {
                pivot = i;
                best = relative;
            }
        }
        if (best <= n * DBL_EPSILON)
            return 0;
        pivots[k] = pivot;
        if (pivot != k) {
            double scale = scales[k];
            scales[k] = scales[pivot];
            scales[pivot] = scale;
            for (unsigned j = 0; j < n; ++j) {
                double value = lu[k * n + j];
                lu[k * n + j] = lu[pivot * n + j];
                lu[pivot * n + j] = value;
            }
        }
        for (unsigned i = k + 1; i < n; ++i) {
            double ratio = lu[i * n + k] / lu[k * n + k];
            lu[i * n + k] = ratio;
            for (unsigned j = k + 1; j < n; ++j)
                lu[i * n + j] -= ratio * lu[k * n + j];
        }
    }
    return 1;
}

static Decimal read_factor_source(const void *source, unsigned index)
{
    const Decimal *values = source;
    return values[index];
}

void matrix_solve_column(const double *lu, const uint8_t *pivots, unsigned n, double *values)
{
    for (unsigned i = 0; i < n; ++i) {
        double value = values[pivots[i]];
        values[pivots[i]] = values[i];
        for (unsigned j = 0; j < i; ++j)
            value -= lu[i * n + j] * values[j];
        values[i] = value;
    }
    for (unsigned i = n; i-- > 0;) {
        for (unsigned j = i + 1; j < n; ++j)
            values[i] -= lu[i * n + j] * values[j];
        values[i] /= lu[i * n + i];
    }
}

typedef MatrixWide Wide;

static Wide wide_sum(double a, double b)
{
    double sum = a + b;
    double part = sum - a;
    return (Wide){sum, (a - (sum - part)) + (b - part)};
}

static Wide wide_subtract(Wide a, Wide b)
{
    Wide sum = wide_sum(a.hi, -b.hi);
    return wide_sum(sum.hi, sum.lo + (a.lo - b.lo));
}

static double split_high(double value)
{
    double split = 134217729.0 * value;
    return split - (split - value);
}

static Wide wide_multiply(Wide a, Wide b)
{
    double product = a.hi * b.hi;
    double ah = split_high(a.hi), al = a.hi - ah;
    double bh = split_high(b.hi), bl = b.hi - bh;
    double error = (((ah * bh - product) + ah * bl) + al * bh) + al * bl;
    error += a.hi * b.lo + a.lo * b.hi;
    return wide_sum(product, error);
}

static Wide wide_divide(Wide a, Wide b)
{
    double q = a.hi / b.hi;
    Wide remainder = wide_subtract(a, wide_multiply((Wide){q, 0}, b));
    double correction = remainder.hi / b.hi;
    remainder = wide_subtract(remainder, wide_multiply((Wide){correction, 0}, b));
    return wide_sum(q, correction + remainder.hi / b.hi);
}

static Wide wide_decimal(Decimal value)
{
    /* Residuals can carry more than the ten digits of a stored value. */
    Wide result = wide_sum((double)(value.mantissa / 100000000) * 100000000,
                           (double)(value.mantissa % 100000000));
    int scale = value.scale;
    Wide power = {10, 0}, multiplier = {1, 0};
    unsigned places = scale < 0 ? -scale : scale;
    while (places) {
        if (places & 1)
            multiplier = wide_multiply(multiplier, power);
        places >>= 1;
        if (places)
            power = wide_multiply(power, power);
    }
    return scale < 0 ? wide_divide(result, multiplier) : wide_multiply(result, multiplier);
}

int matrix_factor_wide_read(MatrixWide *lu, DecimalReader read, const void *source,
                            unsigned n, uint8_t *pivots, void (*service)(void))
{
    double scales[MATRIX_MAX_ORDER];
    if (!n || n > MATRIX_MAX_ORDER)
        return 0;
    for (unsigned i = 0; i < n; ++i) {
        if (service)
            service();
        scales[i] = 0;
        for (unsigned j = 0; j < n; ++j) {
            Wide value = wide_decimal(read(source, i * n + j));
            lu[i * n + j] = value;
            if (absolute(value.hi) > scales[i])
                scales[i] = absolute(value.hi);
        }
        if (!scales[i])
            return 0;
    }
    for (unsigned k = 0; k < n; ++k) {
        if (service)
            service();
        unsigned pivot = k;
        double best = 0;
        for (unsigned i = k; i < n; ++i) {
            double relative = absolute(lu[i * n + k].hi) / scales[i];
            if (relative >= best) {
                pivot = i;
                best = relative;
            }
        }
        if (best <= 16 * n * DBL_EPSILON * DBL_EPSILON)
            return 0;
        pivots[k] = pivot;
        if (pivot != k) {
            double scale = scales[k];
            scales[k] = scales[pivot];
            scales[pivot] = scale;
            for (unsigned j = 0; j < n; ++j) {
                Wide value = lu[k * n + j];
                lu[k * n + j] = lu[pivot * n + j];
                lu[pivot * n + j] = value;
            }
        }
        for (unsigned i = k + 1; i < n; ++i) {
            if (service)
                service();
            Wide ratio = wide_divide(lu[i * n + k], lu[k * n + k]);
            lu[i * n + k] = ratio;
            for (unsigned j = k + 1; j < n; ++j)
                lu[i * n + j] = wide_subtract(lu[i * n + j], wide_multiply(ratio, lu[k * n + j]));
        }
    }
    return 1;
}

#ifndef LE_RENODE_ONLY
static
#endif
void matrix_solve_wide_column(const MatrixWide *lu, const uint8_t *pivots, unsigned n,
                              const Decimal *rhs, unsigned stride, double *solution)
{
    Wide values[MATRIX_MAX_ORDER];
    for (unsigned i = 0; i < n; ++i)
        values[i] = wide_decimal(rhs[i * stride]);
    for (unsigned i = 0; i < n; ++i) {
        Wide value = values[pivots[i]];
        values[pivots[i]] = values[i];
        for (unsigned j = 0; j < i; ++j)
            value = wide_subtract(value, wide_multiply(lu[i * n + j], values[j]));
        values[i] = value;
    }
    for (unsigned i = n; i-- > 0;) {
        for (unsigned j = i + 1; j < n; ++j)
            values[i] = wide_subtract(values[i], wide_multiply(lu[i * n + j], values[j]));
        values[i] = wide_divide(values[i], lu[i * n + i]);
        solution[i] = values[i].hi;
    }
}

static double residual_column(const Decimal *a, const Decimal *b, unsigned stride,
                              const Decimal *guess, unsigned n, Decimal *residual)
{
    double largest = 0;
    for (unsigned i = 0; i < n; ++i) {
        residual[i] = decimal_residual(a + i * n, guess, n, b[i * stride]);
        double magnitude = absolute(decimal_to_working(residual[i]));
        if (magnitude > largest)
            largest = magnitude;
    }
    return largest;
}

static void refine_column(const Decimal *a, const Decimal *b, unsigned stride,
                          const double *lu, const Wide *wide_lu, const uint8_t *pivots,
                          unsigned n, Decimal *guess)
{
    /* Form b - A*x in decimal so a small residual survives cancellation. */
    Decimal residual[MATRIX_MAX_ORDER];
    double best = residual_column(a, b, stride, guess, n, residual);
    for (unsigned pass = 0; pass < 3 && best; ++pass) {
        double correction[MATRIX_MAX_ORDER];
        if (wide_lu) {
            matrix_solve_wide_column(wide_lu, pivots, n, residual, 1, correction);
        } else {
            for (unsigned i = 0; i < n; ++i)
                correction[i] = decimal_to_working(residual[i]);
            matrix_solve_column(lu, pivots, n, correction);
        }
        Decimal candidate[MATRIX_MAX_ORDER];
        uint32_t overflow = 0;
        for (unsigned i = 0; i < n; ++i) {
            double value = decimal_to_working(guess[i]) + correction[i];
            if (!__builtin_isfinite(value))
                return;
            candidate[i] = decimal_from_working(value, 0, &overflow);
        }
        double next = residual_column(a, b, stride, candidate, n, residual);
        if (overflow || next >= best)
            return;
        for (unsigned i = 0; i < n; ++i)
            guess[i] = candidate[i];
        best = next;
    }
}

typedef struct {
    union {
        double normal[MATRIX_CAPACITY];
        Wide wide[MATRIX_CAPACITY];
    } lu;
    uint8_t pivots[MATRIX_MAX_ORDER];
    int wide;
} MatrixFactors;

static const Decimal *matrix_source(const MatrixMemory *memory, unsigned matrix)
{
    return (memory->factored[matrix] ? memory->original : memory->elements) +
           offset(memory, matrix);
}

static int prepare_factors(const MatrixMemory *memory, unsigned matrix, MatrixFactors *work)
{
    unsigned n = memory->dimensions[matrix].rows;
    unsigned previous = memory->factored[matrix];
    const Decimal *source = matrix_source(memory, matrix);
    work->wide = previous == MATRIX_LU_WIDE;
    if (!previous) {
        work->wide = matrix_factor_read(work->lu.normal, read_factor_source, source,
                                        n, work->pivots, 0) <= 0;
    } else if (!work->wide) {
        unsigned first = offset(memory, matrix);
        for (unsigned i = 0; i < n * n; ++i)
            work->lu.normal[i] = memory->factors[first + i];
        for (unsigned i = 0; i < n; ++i)
            work->pivots[i] = memory->pivots[matrix][i];
    }

    /* Wide factors are reconstructed from the saved original coefficients. */
    return !work->wide || matrix_factor_wide_read(work->lu.wide, read_factor_source, source,
                                                        n, work->pivots, 0);
}

static double factor_value(const MatrixFactors *work, unsigned index)
{
    return work->wide ? work->lu.wide[index].hi : work->lu.normal[index];
}

static void save_factors(MatrixMemory *memory, unsigned matrix, const MatrixFactors *work,
                         uint32_t *overflow)
{
    unsigned n = memory->dimensions[matrix].rows;
    if (!n || memory->factored[matrix])
        return;
    unsigned first = offset(memory, matrix);
    for (unsigned i = 0; i < n * n; ++i) {
        double value = factor_value(work, i);
        memory->factors[first + i] = value;
        memory->original[first + i] = memory->elements[first + i];
        memory->elements[first + i] = decimal_from_working(value, 0, overflow);
    }
    for (unsigned i = 0; i < n; ++i)
        memory->pivots[matrix][i] = work->pivots[i];
    memory->factored[matrix] = work->wide ? MATRIX_LU_WIDE : MATRIX_LU;
}

static void unary_result(Calculator *calc, Decimal value)
{
    calc->last_x = calc->stack[0];
    if (calc->complex_mode)
        calc->last_imaginary = calc->imaginary[0];
    calc->lift = 0;
    push(calc, value);
    calc->retain_imaginary_entry = 0;
}

static unsigned matrix_determinant(Calculator *calc, MatrixMemory *memory)
{
    if (calc->stack[0].scale != MATRIX_DESCRIPTOR_SCALE)
        return INVALID_DATA;
    unsigned matrix = calc->stack[0].mantissa;
    MatrixDimensions dims = memory->dimensions[matrix];
    if (dims.rows != dims.columns)
        return BAD_ARGUMENT;
    unsigned n = dims.rows;
    const Decimal *source = matrix_source(memory, matrix);
    uint32_t overflow = 0;
    /* Nut leaves small operands in their current form after MATRIX 9. */
    if (n <= 2) {
        unary_result(calc, decimal_determinant(source, n, 0, &overflow));
        return overflow;
    }
    MatrixFactors work;
    int factored = prepare_factors(memory, matrix, &work);
    Decimal result;

    /* The exact calculation resolves pivots that the working precision
       cannot, and avoids amplifying rounding around small determinants. */
    double largest = 0;
    for (unsigned i = 0; i < n * n; ++i) {
        double value = absolute(decimal_to_working(source[i]));
        if (value > largest)
            largest = value;
    }
    int exact = !factored || work.wide;
    double product = 1;
    int scale = 0;
    for (unsigned i = 0; !exact && i < n; ++i) {
        double pivot = factor_value(&work, i * n + i);
        if (absolute(pivot) < largest * 1e-5) {
            exact = 1;
        } else {
            while (absolute(pivot) >= 10) {
                pivot *= 0.1;
                ++scale;
            }
            while (absolute(pivot) < 1) {
                pivot *= 10;
                --scale;
            }
            product *= work.pivots[i] == i ? pivot : -pivot;
        }
    }
    int nonzero = 1;
    result = exact ? decimal_determinant(source, n, &nonzero, &overflow)
                   : decimal_from_working(product, scale, &overflow);
    if (factored && nonzero)
        save_factors(memory, matrix, &work, &overflow);
    unary_result(calc, result);
    return overflow;
}

static int zero_cofactor(const Decimal *source, unsigned n, unsigned row, unsigned col)
{
    Decimal minor[(MATRIX_MAX_ORDER - 1) * (MATRIX_MAX_ORDER - 1)];
    unsigned next = 0;
    for (unsigned i = 0; i < n; ++i) {
        if (i == row)
            continue;
        for (unsigned j = 0; j < n; ++j)
            if (j != col)
                minor[next++] = source[i * n + j];
    }
    int nonzero;
    uint32_t overflow = 0;
    decimal_determinant(minor, n - 1, &nonzero, &overflow);
    return !nonzero;
}

static void remove_inverse_noise(const Decimal *source, unsigned n, unsigned column, Decimal *guess)
{
    double largest = 0;
    for (unsigned i = 0; i < n; ++i) {
        double magnitude = absolute(decimal_to_working(guess[i]));
        if (magnitude > largest)
            largest = magnitude;
    }
    for (unsigned i = 0; i < n; ++i)
        if (guess[i].mantissa && absolute(decimal_to_working(guess[i])) <= largest * (16 * n * DBL_EPSILON)
            && zero_cofactor(source, n, column, i))
            guess[i] = zero;
}

static int solve_decimal_column(const Decimal *source, const Decimal *target, unsigned stride,
                                const double *lu, const Wide *wide_lu, const uint8_t *pivots,
                                unsigned n, Decimal *guess, uint32_t *overflow)
{
    double values[n];
    if (wide_lu) {
        matrix_solve_wide_column(wide_lu, pivots, n, target, stride, values);
    } else {
        for (unsigned i = 0; i < n; ++i)
            values[i] = decimal_to_working(target[i * stride]);
        matrix_solve_column(lu, pivots, n, values);
    }
    for (unsigned i = 0; i < n; ++i) {
        if (!__builtin_isfinite(values[i]))
            return 0;
        guess[i] = decimal_from_working(values[i], 0, overflow);
    }
    if (!*overflow)
        refine_column(source, target, stride, lu, wide_lu, pivots, n, guess);
    return 1;
}

unsigned matrix_inverse_small(const Decimal *source, unsigned n, Decimal *result)
{
    if (!n || n > 2)
        return BAD_ARGUMENT;
    union {
        double normal[4];
        Wide wide[4];
    } factors;
    uint8_t pivots[2];
    int wide = matrix_factor_read(factors.normal, read_factor_source, source, n, pivots, 0) <= 0;
    if (wide && !matrix_factor_wide_read(factors.wide, read_factor_source, source, n, pivots, 0))
        return SINGULAR;

    unsigned overflow = 0;
    for (unsigned column = 0; column < n; ++column) {
        Decimal target[2] = {zero, zero}, guess[2];
        target[column] = one;
        uint32_t column_overflow = 0;
        if (!solve_decimal_column(source, target, 1, wide ? 0 : factors.normal,
                                  wide ? factors.wide : 0, pivots, n, guess, &column_overflow))
            return SINGULAR;
        if (!column_overflow)
            remove_inverse_noise(source, n, column, guess);
        for (unsigned row = 0; row < n; ++row)
            result[row * n + column] = guess[row];
        overflow |= column_overflow;
    }
    return overflow;
}

static unsigned matrix_solve(Calculator *calc, MatrixMemory *memory, int inverse)
{
    if (calc->stack[0].scale != MATRIX_DESCRIPTOR_SCALE ||
        (!inverse && calc->stack[1].scale != MATRIX_DESCRIPTOR_SCALE))
        return INVALID_DATA;
    unsigned coefficient = calc->stack[0].mantissa;
    unsigned rhs = inverse ? coefficient : calc->stack[1].mantissa;
    unsigned dest = memory->result;
    MatrixDimensions a = memory->dimensions[coefficient], b = memory->dimensions[rhs];
    if (a.rows != a.columns || b.rows != a.rows || (!inverse && dest == coefficient))
        return BAD_ARGUMENT;
    unsigned size = count(b), n = a.rows;
    if (offset(memory, MATRIX_COUNT) - count(memory->dimensions[dest]) + size > MATRIX_CAPACITY)
        return NO_MEMORY;

    MatrixFactors work;
    if (!prepare_factors(memory, coefficient, &work))
        return SINGULAR;
    const Decimal *source = matrix_source(memory, coefficient);
    unsigned rhs_first = offset(memory, rhs);
    unsigned stride = inverse ? 1 : b.columns;
    uint32_t overflow = 0;
    for (unsigned col = 0; col < b.columns; ++col) {
        Decimal guess[MATRIX_MAX_ORDER], identity[MATRIX_MAX_ORDER];
        uint32_t column_overflow = 0;
        const Decimal *target = memory->elements + rhs_first + col;
        if (inverse) {
            for (unsigned i = 0; i < n; ++i)
                identity[i] = i == col ? one : zero;
            target = identity;
        }
        if (!solve_decimal_column(source, target, stride, work.wide ? 0 : work.lu.normal,
                                  work.wide ? work.lu.wide : 0, work.pivots,
                                  n, guess, &column_overflow))
            return SINGULAR;
        if (inverse && !column_overflow)
            remove_inverse_noise(source, n, col, guess);
        for (unsigned i = 0; i < n; ++i)
            memory->result_elements[i * b.columns + col] = guess[i];
        overflow |= column_overflow;
    }
    if (!inverse)
        save_factors(memory, coefficient, &work, &overflow);
    resize(memory, dest, b.rows, b.columns);
    unsigned first = offset(memory, dest);
    for (unsigned i = 0; i < size; ++i)
        memory->elements[first + i] = memory->result_elements[i];
    if (inverse)
        unary_result(calc, descriptor(dest));
    else
        binary_result(calc, dest);
    return overflow;
}

static void store_result(MatrixMemory *memory, unsigned dest, unsigned rows, unsigned cols)
{
    resize(memory, dest, rows, cols);
    unsigned first = offset(memory, dest);
    for (unsigned i = 0; i < rows * cols; ++i)
        memory->elements[first + i] = memory->result_elements[i];
}

static unsigned matrix_product(Calculator *calc, MatrixMemory *memory, int transpose, int residual)
{
    Decimal x = calc->stack[0], y = calc->stack[1];
    if (x.scale != MATRIX_DESCRIPTOR_SCALE || y.scale != MATRIX_DESCRIPTOR_SCALE)
        return BAD_ARGUMENT;
    unsigned dest = memory->result;
    MatrixDimensions ld = memory->dimensions[y.mantissa], rd = memory->dimensions[x.mantissa];
    unsigned rows = transpose ? ld.columns : ld.rows;
    unsigned terms = transpose ? ld.rows : ld.columns;
    if (terms != rd.rows || dest == x.mantissa || dest == y.mantissa)
        return BAD_ARGUMENT;
    MatrixDimensions result = memory->dimensions[dest];
    if (residual && (result.rows != rows || result.columns != rd.columns))
        return BAD_ARGUMENT;
    unsigned size = rows * rd.columns;
    if (offset(memory, MATRIX_COUNT) - count(result) + size > MATRIX_CAPACITY)
        return NO_MEMORY;

    const Decimal *left = memory->elements + offset(memory, y.mantissa);
    const Decimal *right = memory->elements + offset(memory, x.mantissa);
    const Decimal *base = memory->elements + offset(memory, dest);
    unsigned left_stride = transpose ? ld.columns : 1;
    unsigned row_step = transpose ? 1 : ld.columns;
    uint32_t overflow = 0;
    for (unsigned i = 0; i < size; ++i) {
        const Decimal *row = left + i / rd.columns * row_step;
        const Decimal *col = right + i % rd.columns;
        memory->result_elements[i] = residual
            ? decimal_rounded_residual(row, col, terms, rd.columns, base[i], &overflow)
            : decimal_dot(row, col, terms, left_stride, rd.columns, &overflow);
    }
    store_result(memory, dest, rows, rd.columns);
    binary_result(calc, dest);
    return overflow;
}

static unsigned matrix_arithmetic(Calculator *calc, MatrixMemory *memory, unsigned key)
{
    Decimal x = calc->stack[0], y = calc->stack[1];
    int x_matrix = x.scale == MATRIX_DESCRIPTOR_SCALE;
    int y_matrix = y.scale == MATRIX_DESCRIPTOR_SCALE;
    if (key == MULTIPLY && x_matrix && y_matrix)
        return matrix_product(calc, memory, 0, 0);
    unsigned dest = memory->result;
    const Decimal *left = y_matrix ? memory->elements + offset(memory, y.mantissa) : &y;
    const Decimal *right = x_matrix ? memory->elements + offset(memory, x.mantissa) : &x;
    MatrixDimensions ld = y_matrix ? memory->dimensions[y.mantissa] : memory->dimensions[x.mantissa];
    MatrixDimensions rd = x_matrix ? memory->dimensions[x.mantissa] : ld;
    if (ld.rows != rd.rows || ld.columns != rd.columns)
        return BAD_ARGUMENT;

    unsigned cols = ld.columns;
    unsigned size = ld.rows * cols;
    if (offset(memory, MATRIX_COUNT) - count(memory->dimensions[dest]) + size > MATRIX_CAPACITY)
        return NO_MEMORY;

    uint32_t overflow = 0;
    for (unsigned i = 0; i < size; ++i) {
        Decimal a = left[y_matrix ? i : 0], b = right[x_matrix ? i : 0];
        if (key == MINUS)
            b.mantissa = -b.mantissa;
        memory->result_elements[i] = key == MULTIPLY ? decimal_multiply(a, b, &overflow)
                                                    : decimal_add(a, b, &overflow);
    }
    store_result(memory, dest, ld.rows, cols);
    binary_result(calc, dest);
    return overflow;
}

static unsigned transpose_matrix(Calculator *calc, MatrixMemory *memory)
{
    if (calc->stack[0].scale != MATRIX_DESCRIPTOR_SCALE)
        return BAD_ARGUMENT;
    unsigned matrix = calc->stack[0].mantissa;
    MatrixDimensions dims = memory->dimensions[matrix];
    const Decimal *source = memory->elements + offset(memory, matrix);
    for (unsigned row = 0; row < dims.rows; ++row)
        for (unsigned col = 0; col < dims.columns; ++col)
            memory->result_elements[col * dims.rows + row] = source[row * dims.columns + col];
    store_result(memory, matrix, dims.columns, dims.rows);
    return 0;
}

enum MatrixTransform {
    INTERLEAVED_TO_PARTITIONED, PARTITIONED_TO_INTERLEAVED,
    PARTITIONED_TO_BLOCK, BLOCK_TO_PARTITIONED
};

static unsigned transform_matrix(Calculator *calc, MatrixMemory *memory, enum MatrixTransform op)
{
    if (calc->stack[0].scale != MATRIX_DESCRIPTOR_SCALE)
        return BAD_ARGUMENT;
    unsigned matrix = calc->stack[0].mantissa;
    MatrixDimensions dims = memory->dimensions[matrix];
    unsigned rows = dims.rows, cols = dims.columns;
    int needs_even_rows = op == PARTITIONED_TO_INTERLEAVED || op == PARTITIONED_TO_BLOCK;
    if ((needs_even_rows ? rows : cols) % 2)
        return BAD_ARGUMENT;

    unsigned new_rows = rows, new_cols = cols;
    switch (op) {
    case INTERLEAVED_TO_PARTITIONED:
        new_rows *= 2;
        new_cols /= 2;
        break;
    case PARTITIONED_TO_INTERLEAVED:
        new_rows /= 2;
        new_cols *= 2;
        break;
    case PARTITIONED_TO_BLOCK:
        new_cols *= 2;
        break;
    case BLOCK_TO_PARTITIONED:
        new_cols /= 2;
        break;
    }
    if (offset(memory, MATRIX_COUNT) - count(dims) + new_rows * new_cols > MATRIX_CAPACITY)
        return NO_MEMORY;

    const Decimal *source = memory->elements + offset(memory, matrix);
    Decimal *target = memory->result_elements;
    for (unsigned row = 0; row < new_rows; ++row) {
        for (unsigned col = 0; col < new_cols; ++col) {
            unsigned r = row, c = col;
            int negate = 0;
            switch (op) {
            case INTERLEAVED_TO_PARTITIONED:
                r = row % rows;
                c = 2 * col + (row >= rows);
                break;
            case PARTITIONED_TO_INTERLEAVED:
                r += col % 2 * new_rows;
                c /= 2;
                break;
            case PARTITIONED_TO_BLOCK:
                if (col >= cols) {
                    c -= cols;
                    negate = row < rows / 2;
                    r = negate ? row + rows / 2 : row - rows / 2;
                }
                break;
            case BLOCK_TO_PARTITIONED:
                break;
            }
            Decimal value = source[r * cols + c];
            if (negate)
                value.mantissa = -value.mantissa;
            target[row * new_cols + col] = value;
        }
    }
    store_result(memory, matrix, new_rows, new_cols);
    return 0;
}

static Decimal row_norm(const Decimal *source, MatrixDimensions dims, uint32_t *error)
{
    Decimal best = zero;
    for (unsigned row = 0; row < dims.rows; ++row) {
        Decimal sum = decimal_absolute_sum(source + row * dims.columns, dims.columns, error);
        if (sum.mantissa && (!best.mantissa || sum.scale > best.scale ||
            (sum.scale == best.scale && sum.mantissa > best.mantissa)))
            best = sum;
    }
    return best;
}

static unsigned matrix_norm(Calculator *calc, MatrixMemory *memory, int frobenius)
{
    if (calc->stack[0].scale != MATRIX_DESCRIPTOR_SCALE) {
        calc->last_x = calc->stack[0];
        if (calc->complex_mode)
            calc->last_imaginary = calc->imaginary[0];
        return 0;
    }
    unsigned matrix = calc->stack[0].mantissa;
    MatrixDimensions dims = memory->dimensions[matrix];
    const Decimal *source = memory->elements + offset(memory, matrix);
    uint32_t overflow = 0;
    Decimal result = frobenius ? decimal_euclidean_norm(source, count(dims), &overflow)
                               : row_norm(source, dims, &overflow);
    unary_result(calc, result);
    return overflow;
}

static int matrix_letter(unsigned key)
{
    switch (key) {
    case SQRT: return 0;
    case E_TO_X: return 1;
    case TEN_TO_X: return 2;
    case POWER: return 3;
    case RECIPROCAL: return 4;
    default: return -1;
    }
}

static unsigned access_element(Calculator *calc, MatrixMemory *memory,
                               unsigned matrix, unsigned operation)
{
    int from_stack = operation == STACK_STORE || operation == STACK_RECALL;
    int storing = operation == STORE || operation == STACK_STORE;
    int row = matrix_index_value(from_stack ? calc->stack[1] : memory->registers[0]);
    int col = matrix_index_value(from_stack ? calc->stack[0] : memory->registers[1]);
    MatrixDimensions dims = memory->dimensions[matrix];
    if (row < 1 || row > dims.rows || col < 1 || col > dims.columns)
        return BAD_INDEX;
    Decimal *element = &memory->elements[offset(memory, matrix) + (row - 1) * dims.columns + col - 1];
    if (storing) {
        Decimal value = calc->stack[from_stack ? 2 : 0];
        if (value.scale == MATRIX_DESCRIPTOR_SCALE)
            return INVALID_DATA;
        *element = value;
        memory->factored[matrix] = 0;
        if (from_stack) {
            drop(calc);
            drop(calc);
        }
    } else {
        if (from_stack) {
            drop(calc);
            calc->lift = 0;
        }
        push(calc, *element);
    }
    if (!from_stack && memory->user) {
        if (++col > dims.columns) {
            col = 1;
            if (++row > dims.rows)
                row = 1;
            memory->registers[0] = matrix_updated_index(memory->registers[0], row);
        }
        memory->registers[1] = matrix_updated_index(memory->registers[1], col);
    }
    return 0;
}

static unsigned matrix_operation(Calculator *calc, MatrixMemory *memory,
                                 unsigned operation, unsigned matrix)
{
    MatrixDimensions dims = memory->dimensions[matrix];
    switch (operation) {
    case DIMENSION: {
        int columns = matrix_index_value(calc->stack[0]);
        int rows = columns == 0 ? 0 : matrix_index_value(calc->stack[1]);
        if (rows < 0 || columns < 0 || rows > 99 || columns > 99)
            return BAD_INDEX;
        return resize(memory, matrix, rows, columns) ? 0 : NO_MEMORY;
    }
    case RECALL_DIMENSIONS:
        push(calc, number(dims.rows));
        push(calc, number(dims.columns));
        return 0;
    case DESCRIPTOR:
        push(calc, descriptor(matrix));
        return 0;
    case SELECT_RESULT:
        memory->result = matrix;
        return 0;
    case FILL:
        if (calc->stack[0].scale == MATRIX_DESCRIPTOR_SCALE) {
            unsigned source = calc->stack[0].mantissa;
            MatrixDimensions size = memory->dimensions[source];
            if (!resize(memory, matrix, size.rows, size.columns))
                return NO_MEMORY;
            unsigned src = offset(memory, source), dst = offset(memory, matrix);
            for (unsigned i = 0; i < count(size); ++i)
                memory->elements[dst + i] = memory->elements[src + i];
        } else {
            unsigned first = offset(memory, matrix);
            for (unsigned i = 0; i < count(dims); ++i)
                memory->elements[first + i] = calc->stack[0];
            memory->factored[matrix] = 0;
        }
        return 0;
    default:
        return access_element(calc, memory, matrix, operation);
    }
}

static unsigned finish_prefix(Calculator *calc, MatrixMemory *memory, unsigned key)
{
    unsigned operation = memory->prefix;
    memory->prefix = 0;
    if (operation == MATRIX_COMMAND) {
        if (key == 0) {
            for (unsigned i = 0; i < MATRIX_COUNT; ++i) {
                memory->dimensions[i] = (MatrixDimensions){0, 0};
                memory->factored[i] = 0;
            }
        } else if (key == 1) {
            memory->registers[0] = memory->registers[1] = one;
        } else if (key == 2 || key == 3) {
            return transform_matrix(calc, memory, key == 2 ? PARTITIONED_TO_BLOCK : BLOCK_TO_PARTITIONED);
        } else if (key == 4) {
            return transpose_matrix(calc, memory);
        } else if (key == 5 || key == 6) {
            return matrix_product(calc, memory, key == 5, key == 6);
        } else if (key == 7 || key == 8) {
            return matrix_norm(calc, memory, key == 8);
        } else if (key == 9) {
            return matrix_determinant(calc, memory);
        } else {
            return INVALID_DATA;
        }
        return 0;
    }
    if ((operation == STORE || operation == RECALL) && key < 10) {
        if (operation == STORE)
            memory->registers[key] = calc->stack[0];
        else
            push(calc, memory->registers[key]);
        return 0;
    }
    if (key == EEX && (operation == STORE || operation == RECALL)) {
        if (operation == RECALL) {
            push(calc, descriptor(memory->result));
        } else if (calc->stack[0].scale == MATRIX_DESCRIPTOR_SCALE) {
            memory->result = calc->stack[0].mantissa;
        } else {
            return BAD_ARGUMENT;
        }
        return 0;
    }
    int matrix = matrix_letter(key);
    return matrix < 0 ? INVALID_DATA : matrix_operation(calc, memory, operation, matrix);
}

void matrix_key(Calculator *calc, MatrixMemory *memory, unsigned key)
{
    unsigned prefix = memory->prefix;
    if (prefix) {
        if (key == BACKSPACE) {
            memory->prefix = 0;
            return;
        }
        if (prefix == STORE || prefix == RECALL) {
            if (key == CHS || key == SHIFT_G || (key == SIN && prefix == RECALL)) {
                memory->prefix = key == CHS ? (prefix == STORE ? FILL : DESCRIPTOR)
                    : key == SHIFT_G ? (prefix == STORE ? STACK_STORE : STACK_RECALL)
                    : RECALL_DIMENSIONS;
                return;
            }
        }
        unsigned error = finish_prefix(calc, memory, key);
        calc->entering = 0;
        calc->error = error;
        if (!error) {
            calc->lift = 1;
            calc->retain_imaginary_entry = 0;
        }
        return;
    }
    if (calc->shift == 1 && (key == SIN || key == CHS || key == RCL || key == EEX)) {
        calc->shift = 0;
        if (key == RCL) {
            memory->user ^= 1;
            if (calc->entering)
                calc->lift = 1;
            calc->entering = 0;
        } else {
            memory->prefix = key == SIN ? DIMENSION : key == EEX ? SELECT_RESULT : MATRIX_COMMAND;
        }
        return;
    }
    if (!calc->shift && (key == STO || key == RCL)) {
        memory->prefix = key == STO ? STORE : RECALL;
        return;
    }
    if (key == PLUS && calc->shift && calc->stack[0].scale == MATRIX_DESCRIPTOR_SCALE) {
        enum MatrixTransform op = calc->shift == 1 ? INTERLEAVED_TO_PARTITIONED
                                                  : PARTITIONED_TO_INTERLEAVED;
        calc->shift = 0;
        calc->entering = 0;
        calc->error = transform_matrix(calc, memory, op);
        if (!calc->error) {
            calc->lift = 1;
            calc->retain_imaginary_entry = 0;
        }
        return;
    }
    if (key == RECIPROCAL && calc->shift == memory->user &&
        calc->stack[0].scale == MATRIX_DESCRIPTOR_SCALE) {
        calc->shift = 0;
        calc->error = matrix_solve(calc, memory, 1);
        calc->entering = 0;
        return;
    }
    if (!calc->shift && (key == PLUS || key == MINUS || key == MULTIPLY || key == DIVIDE) &&
        (calc->stack[0].scale == MATRIX_DESCRIPTOR_SCALE ||
         calc->stack[1].scale == MATRIX_DESCRIPTOR_SCALE)) {
        calc->error = key == DIVIDE ? matrix_solve(calc, memory, 0)
                                   : matrix_arithmetic(calc, memory, key);
        calc->entering = 0;
        return;
    }
    calculator_key(calc, key);
}
