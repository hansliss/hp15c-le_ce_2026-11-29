#ifndef HP15C_FEASIBILITY_RUNTIME_H
#define HP15C_FEASIBILITY_RUNTIME_H

#include "core.h"
#include <stdbool.h>

enum {
    FC_POINT = 64, FC_RETURN, FC_STOP, FC_PAUSE, FC_TEST_ZERO, FC_DEG, FC_RAD, FC_GRAD,
    FC_LABEL, FC_GOTO, FC_CALL, FC_STORE, FC_RECALL, FC_FIX, FC_SCI, FC_ENG,
    FC_SOLVE, FC_INTEGRATE, FC_DIM, FC_MATRIX_STORE, FC_MATRIX_RECALL,
    FC_MATRIX_DESCRIPTOR, FC_MATRIX_DIMENSIONS, FC_RESULT, FC_MATRIX_OP,
    FC_RECALL_RESULT, FC_SET_FLAG, FC_CLEAR_FLAG, FC_TEST_FLAG, FC_ROLL_DOWN, FC_ROLL_UP, FC_ROUND,
    FC_DSE, FC_ISG, FC_TEST, FC_TEST_LE, FC_EXCHANGE_REGISTER,
    FC_STORE_ADD, FC_STORE_SUBTRACT, FC_STORE_MULTIPLY, FC_STORE_DIVIDE,
    FC_RECALL_ADD, FC_RECALL_SUBTRACT, FC_RECALL_MULTIPLY, FC_RECALL_DIVIDE, FC_PI,
    FC_RANDOM, FC_RANDOM_STORE, FC_RANDOM_RECALL, FC_SIGMA_ADD, FC_SIGMA_SUBTRACT,
    FC_SIGMA_CLEAR, FC_SIGMA_RECALL, FC_MEAN, FC_STDDEV, FC_REGRESSION, FC_ESTIMATE,
    FC_CLEAR_REGISTERS, FC_MATRIX_STORE_STACK, FC_MATRIX_RECALL_STACK, FC_MATRIX_FILL, FC_STORE_RESULT
};
enum { FC_OK, FC_DOMAIN, FC_LABEL_MISSING, FC_STORAGE, FC_PROGRAM, FC_UNSUPPORTED, FC_POWER,
       FC_BAD_ADDRESS, FC_DIVIDE_ZERO, FC_MATRIX_TEST_ERROR, FC_NO_ROOT, FC_NUMERICAL_NESTING,
       FC_BAD_FLAG, FC_RETURN_DEPTH_ERROR, FC_MATRIX_ARGUMENT, FC_STATISTICS_ERROR, FC_WIDE_UNAVAILABLE };
enum { FC_VIEW_NONE, FC_VIEW_MEMORY, FC_VIEW_MANTISSA, FC_VIEW_IMAGINARY };
enum { FC_VIEW_MANTISSA_PINNED = 4, FC_VIEW_MANTISSA_LAST = 7 };
static inline bool fc_mantissa_view(unsigned view)
{
    return view == FC_VIEW_MANTISSA ||
           (view >= FC_VIEW_MANTISSA_PINNED && view <= FC_VIEW_MANTISSA_LAST);
}
enum { FC_IDLE, FC_RUNNING, FC_PAUSED, FC_TIMED_PAUSE };
enum { FC_LABEL_A = 10, FC_LABEL_E = 14, FC_MATRIX_USER = 128 };
enum { FC_DOTTED_REGISTER = 10, FC_DOTTED_LABEL = 16 };
enum { FC_OPERAND_I = 126, FC_OPERAND_INDIRECT = 127 };
enum { FC_REGISTER_MATRIX = 100 };
enum { FC_STOCK_MATRIX_ORDER = 8, FC_OVERFLOW_FLAG = 1u << 9, FC_COMMA_RADIX = 1u << 15 };
#ifdef FEASIBILITY_DECIMAL34
#include "decimal34.h"
typedef Decimal34Stored FcStoredValue;
#else
/* Binary decimal coefficient, sign and optional matrix pivot tag, then scale. */
typedef struct {
    uint8_t coefficient[5];
    int8_t scale;
} FcStoredValue;
#endif

#ifdef HP15C_BOARD_CE
#define FC_RETAINED_BYTES (26 * 1024)
#else
#define FC_RETAINED_BYTES (2 * 1024)
#endif

enum {
#if defined(HP15C_BOARD_CE) && defined(FEASIBILITY_DECIMAL34)
    FC_ARENA_BYTES = 26352,
#elif defined(HP15C_BOARD_CE)
    FC_ARENA_BYTES = 26466,
#elif defined(FEASIBILITY_DECIMAL34)
    FC_ARENA_BYTES = 1776,
#else
    FC_ARENA_BYTES = 1890,
#endif
    FC_RETURN_DEPTH = 7,
    FC_VALUE_BYTES = sizeof(FcStoredValue),
    FC_ARENA_SLOTS = FC_ARENA_BYTES / FC_VALUE_BYTES,
    FC_MATRIX_DIMENSION_MAX = FC_ARENA_SLOTS < UINT8_MAX ? FC_ARENA_SLOTS : UINT8_MAX,
    FC_DISPLAY_BYTES = 24
};

typedef struct {
#ifndef FEASIBILITY_DECIMAL34
    uint64_t entry;
#endif
    FcStoredValue stack[4], imaginary[4], last_x, last_imaginary;
    uint8_t format; /* Display decimals in low nibble, angle mode above. */
    uint8_t flags;
} RetainedCalculator;

typedef struct {
    uint16_t pc;
    uint16_t returns[FC_RETURN_DEPTH];
    uint8_t depth, status;
} ProgramRun;

typedef struct {
    uint8_t rows, columns;
} ArenaMatrix;

/* Both numerical engines begin with the same board-visible state. */
#define FC_FRONTEND_MEMBERS \
    uint32_t signature; \
    uint8_t temporary_view, result_matrix, user_mode, entry_digits; \
    Calculator *calc; \
    ProgramRun run; \
    uint16_t program_length, edit_at, line_number; \
    uint16_t registers; \
    ArenaMatrix matrices[5]; \
    uint8_t editing, shift, prefix, format, error, numerical; \
    uint16_t user_flags;

typedef struct {
    FC_FRONTEND_MEMBERS
} CalculatorFrontend;

typedef struct {
    union {
        CalculatorFrontend frontend;
        struct { FC_FRONTEND_MEMBERS };
    };
    RetainedCalculator snapshot;
#ifdef FEASIBILITY_DECIMAL34
    uint8_t fraction : 6, point : 1, negative : 1;
    uint8_t exponent_digits : 2, exponent_entry : 1, exponent_negative : 1, line_digits : 2;
    uint8_t exponent;
    uint8_t raw_entry[(D34_DIGITS + 1) / 2];
#else
    uint8_t fraction, point, exponent_digits, exponent_entry, exponent_negative, exponent;
    uint8_t negative, line_digits;
#endif
    uint8_t arena[FC_ARENA_BYTES];
    uint8_t index_register[FC_VALUE_BYTES];
    uint64_t random_seed;
} FeasibleCalculator;

#undef FC_FRONTEND_MEMBERS

#ifdef FEASIBILITY_DECIMAL34
static inline unsigned fc_entry_digit(const FeasibleCalculator *state, unsigned position)
{
    return (state->raw_entry[position / 2] >> (4 * (position % 2))) & 15;
}
#endif

#ifdef FEASIBILITY_BOARD
bool fc_board_numerical_poll(bool started);
#endif

#ifdef FC_ENGINE
bool fc_boot(FeasibleCalculator *state, Calculator *working);
void fc_checkpoint(FeasibleCalculator *state);
unsigned fc_execute(FeasibleCalculator *state, unsigned command, unsigned operand);
unsigned fc_step(FeasibleCalculator *state);
bool fc_should_blink(const FeasibleCalculator *state);
unsigned fc_view_release(FeasibleCalculator *state, unsigned contact);
unsigned fc_edit(FeasibleCalculator *state, unsigned command, unsigned operand);
unsigned fc_delete(FeasibleCalculator *state);
unsigned fc_instruction(const FeasibleCalculator *state, unsigned offset,
                        unsigned *command, unsigned *operand);
unsigned fc_resize(FeasibleCalculator *state, unsigned registers, unsigned matrix,
                   unsigned rows, unsigned columns);
unsigned fc_matrix_set(FeasibleCalculator *state, unsigned matrix, unsigned row,
                       unsigned column, Decimal value);
bool fc_matrix_is_factored(const FeasibleCalculator *state, unsigned matrix);
Decimal fc_matrix_get(const FeasibleCalculator *state, unsigned matrix, unsigned row,
                      unsigned column);
unsigned fc_matrix_solve(FeasibleCalculator *state, unsigned coefficients, unsigned rhs);
unsigned fc_free_bytes(const FeasibleCalculator *state);
void fc_display(const FeasibleCalculator *state, char out[FC_DISPLAY_BYTES]);
Decimal fc_matrix_determinant(const FeasibleCalculator *state, unsigned matrix, uint32_t *error);

#endif

#endif
