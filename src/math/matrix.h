#ifndef HP15C_NATIVE_MATRIX_H
#define HP15C_NATIVE_MATRIX_H

#include "core.h"

enum { MATRIX_COUNT = 5, MATRIX_CAPACITY = 64, MATRIX_MAX_ORDER = 8 };
/* Thirteen is the largest square that fits in the expanded retained pool. */
enum { MATRIX_RETAINED_MAX_ORDER = 13 };
enum { MATRIX_FACTOR_ZERO_ROW = -1 };
enum { MATRIX_LU = 1, MATRIX_LU_WIDE };

typedef struct {
    uint8_t rows, columns;
} MatrixDimensions;

typedef struct {
    Decimal elements[MATRIX_CAPACITY];
    Decimal registers[10];
    Decimal result_elements[MATRIX_CAPACITY];
    Decimal original[MATRIX_CAPACITY];
    double factors[MATRIX_CAPACITY];
    MatrixDimensions dimensions[MATRIX_COUNT];
    uint8_t pivots[MATRIX_COUNT][MATRIX_MAX_ORDER];
    uint8_t factored[MATRIX_COUNT];
    uint8_t prefix, user, result;
} MatrixMemory;

int matrix_index_value(Decimal value);
Decimal matrix_updated_index(Decimal previous, unsigned index);
unsigned matrix_inverse_small(const Decimal *source, unsigned order, Decimal *result);
void matrix_init(MatrixMemory *memory);
void matrix_key(Calculator *calc, MatrixMemory *memory, unsigned key);
/* Return one for LU, zero for an unresolved factorization, or MATRIX_FACTOR_ZERO_ROW. */
int matrix_factor_read(double *lu, DecimalReader read, const void *source,
                       unsigned order, uint8_t *pivots, void (*service)(void));

void matrix_solve_column(const double *lu, const uint8_t *pivots, unsigned order,
                         double *values);

/* An unevaluated sum of two binary64 numbers, with about 31 decimal digits. */
typedef struct {
    double hi, lo;
} MatrixWide;

int matrix_factor_wide_read(MatrixWide *lu, DecimalReader read, const void *source,
                            unsigned order, uint8_t *pivots, void (*service)(void));
#ifdef LE_RENODE_ONLY
void matrix_solve_wide_column(const MatrixWide *lu, const uint8_t *pivots,
                              unsigned order, const Decimal *rhs, unsigned stride,
                              double *solution);
#endif

#endif
