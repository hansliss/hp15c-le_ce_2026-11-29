#include "engine_names.h"
#include "precision.h"
#include "progress.h"
#include "numerics.h"
#include "matrix.h"
#include <stdbool.h>
#include <float.h>
#include <stddef.h>

#ifdef FEASIBILITY_DECIMAL34
#define SNAPSHOT_SIGNATURE FC_WIDE_SIGNATURE
#else
#define SNAPSHOT_SIGNATURE FC_CLASSIC_SIGNATURE
#endif
#define MANTISSA_LIMIT UINT64_C(10000000000)
#define MIN_MANTISSA UINT64_C(1000000000)

enum { CONTACT_COS = 13, CONTACT_BACKSPACE = 24, CONTACT_RCL = 34 };

_Static_assert(FC_ARENA_BYTES % FC_VALUE_BYTES == 0, "arena must contain whole value slots");
_Static_assert(FC_ARENA_SLOTS <= UINT16_MAX, "register count must fit in retained state");
_Static_assert(sizeof(FeasibleCalculator) <= FC_RETAINED_BYTES, "retained SRAM budget");

bool fc_should_blink(const FeasibleCalculator *state)
{
    return (state->user_flags & FC_OVERFLOW_FLAG) && !state->editing &&
           !state->error && !state->temporary_view &&
           state->run.status != FC_RUNNING && state->run.status != FC_TIMED_PAUSE;
}

static unsigned complete_arithmetic(FeasibleCalculator *state, unsigned status)
{
    if (status == CALCULATOR_WORKSPACE_ERROR)
        return FC_STORAGE;
    if (status > 1)
        return FC_DOMAIN;
    if (status)
        state->user_flags |= FC_OVERFLOW_FLAG;
    return FC_OK;
}

static unsigned cells(ArenaMatrix matrix)
{
    return (unsigned)matrix.rows * matrix.columns;
}

static unsigned matrix_base(const FeasibleCalculator *state, unsigned matrix)
{
    unsigned base = state->registers;
    for (unsigned i = 0; i < matrix; ++i)
        base += cells(state->matrices[i]);
    return base;
}

unsigned fc_free_bytes(const FeasibleCalculator *state)
{
    return FC_ARENA_BYTES - state->program_length - matrix_base(state, 5) * FC_VALUE_BYTES;
}

#ifndef FEASIBILITY_DECIMAL34
enum {
    VALUE_TAG_BYTE = offsetof(FcStoredValue, scale) - 1,
    VALUE_SCALE_BYTE = offsetof(FcStoredValue, scale),
    VALUE_MAGNITUDE_HIGH = 3, VALUE_PIVOT_SHIFT = 2, VALUE_SIGN = 128
};
#endif

static unsigned slot_offset(unsigned index)
{
    return FC_ARENA_BYTES - (index + 1) * FC_VALUE_BYTES;
}

static uint8_t *slot(FeasibleCalculator *state, unsigned index)
{
    return state->arena + slot_offset(index);
}

#ifdef FEASIBILITY_DECIMAL34
/* Exponent code 255 is outside the numeric range and tags a descriptor. */
static bool wide_descriptor(const FcStoredValue *value)
{
    return (value->bytes[14] >> 2) == 63 && (value->bytes[15] & 3) == 3;
}

static Decimal unpack_value(const uint8_t *p)
{
    const FcStoredValue *stored = (const FcStoredValue *)p;
    if (wide_descriptor(stored))
        return (Decimal){stored->bytes[0], MATRIX_DESCRIPTOR_SCALE};
    Decimal34 value;
    d34_unpack(&value, stored);
    if (!value.digit[0])
        return (Decimal){0, 0};
    int64_t coefficient = 0;
    for (unsigned i = 0; i < 10; ++i)
        coefficient = coefficient * 10 + value.digit[i];
    return (Decimal){value.negative ? -coefficient : coefficient, value.exponent - 9};
}

static void pack_value(uint8_t *p, Decimal value)
{
    FcStoredValue *stored = (FcStoredValue *)p;
    if (value.scale == MATRIX_DESCRIPTOR_SCALE) {
        *stored = (FcStoredValue){.bytes = {[0] = value.mantissa, [14] = 252, [15] = 3}};
        return;
    }
    if (!value.mantissa) {
        *stored = (FcStoredValue){0};
        return;
    }
    Decimal34 wide = {.exponent = value.scale + 9, .negative = value.mantissa < 0};
    uint64_t magnitude = wide.negative ? -value.mantissa : value.mantissa;
    for (unsigned i = 10; i--;) {
        wide.digit[i] = magnitude % 10;
        magnitude /= 10;
    }
    d34_pack(stored, &wide, 0);
}
#else
static Decimal unpack_value(const uint8_t *p)
{
    uint64_t magnitude = p[VALUE_TAG_BYTE] & VALUE_MAGNITUDE_HIGH;
    for (unsigned i = VALUE_TAG_BYTE; i--;)
        magnitude = (magnitude << 8) | p[i];
    int64_t mantissa = magnitude;
    return (Decimal){p[VALUE_TAG_BYTE] & VALUE_SIGN ? -mantissa : mantissa, (int8_t)p[VALUE_SCALE_BYTE]};
}

static void pack_value(uint8_t *p, Decimal value)
{
    uint64_t magnitude = value.mantissa < 0 ? -(uint64_t)value.mantissa : (uint64_t)value.mantissa;
    for (unsigned i = 0; i < VALUE_TAG_BYTE; ++i) {
        p[i] = magnitude;
        magnitude >>= 8;
    }
    p[VALUE_TAG_BYTE] = (uint8_t)magnitude | (value.mantissa < 0 ? VALUE_SIGN : 0u);
    p[VALUE_SCALE_BYTE] = value.scale;
}

#endif

static Decimal read_value(const FeasibleCalculator *state, unsigned index)
{
    return unpack_value(state->arena + slot_offset(index));
}

static void write_value(FeasibleCalculator *state, unsigned index, Decimal value)
{
    pack_value(slot(state, index), value);
}

static void move_slot(FeasibleCalculator *state, unsigned target, unsigned source)
{
    uint8_t *to = slot(state, target);
    const uint8_t *from = slot(state, source);
    for (unsigned i = 0; i < FC_VALUE_BYTES; ++i)
        to[i] = from[i];
}

static bool fits(unsigned bytes, unsigned slots)
{
    return bytes + slots * FC_VALUE_BYTES <= FC_ARENA_BYTES;
}

/* The ten-digit magnitude needs 34 bits. The spare bits in its last
 * byte store pivot row + 1, and an ordinary cell has zero in those bits. */
static unsigned slot_pivot(const FeasibleCalculator *state, unsigned index)
{
#ifdef FEASIBILITY_DECIMAL34
    return state->arena[slot_offset(index) + FC_VALUE_BYTES - 1] >> 2;
#else
    return (state->arena[slot_offset(index) + VALUE_TAG_BYTE] & (VALUE_SIGN - 1)) >> VALUE_PIVOT_SHIFT;
#endif
}

static void set_slot_pivot(FeasibleCalculator *state, unsigned index, unsigned code)
{
#ifdef FEASIBILITY_DECIMAL34
    uint8_t *p = slot(state, index) + FC_VALUE_BYTES - 1;
    *p = (*p & 3u) | (code << 2);
#else
    uint8_t *p = slot(state, index) + VALUE_TAG_BYTE;
    *p = (*p & (VALUE_SIGN | VALUE_MAGNITUDE_HIGH)) | (code << VALUE_PIVOT_SHIFT);
#endif
}

bool fc_matrix_is_factored(const FeasibleCalculator *state, unsigned matrix)
{
    if (matrix >= 5)
        return false;
    ArenaMatrix shape = state->matrices[matrix];
    return shape.rows == shape.columns && shape.rows >= 2 &&
           slot_pivot(state, matrix_base(state, matrix) + cells(shape) - 1) != 0;
}

static unsigned pivot_row(const FeasibleCalculator *state, unsigned index, unsigned row)
{
    unsigned code = slot_pivot(state, index);
    return code ? code - 1 : row;
}

static unsigned resize(FeasibleCalculator *state, unsigned registers, unsigned matrix,
                   unsigned rows, unsigned columns)
{
    if (matrix > 5 || registers < 2 || registers > FC_ARENA_SLOTS ||
        rows > FC_MATRIX_DIMENSION_MAX || columns > FC_MATRIX_DIMENSION_MAX || (!rows != !columns))
        return FC_STORAGE;
    /* matrix=5 resizes registers. Each operation changes just one region. */
    if (matrix < 5 && registers != state->registers)
        return FC_STORAGE;
    ArenaMatrix shape = {rows, columns};
    unsigned first = matrix < 5 ? matrix_base(state, matrix) : 0;
    unsigned before = matrix < 5 ? cells(state->matrices[matrix]) : state->registers;
    unsigned after = matrix < 5 ? cells(shape) : registers;
    unsigned total = matrix_base(state, 5);
    if (!fits(state->program_length, total - before + after))
        return FC_STORAGE;
    if (matrix < 5 &&
        (state->matrices[matrix].rows != rows || state->matrices[matrix].columns != columns)) {
        ArenaMatrix previous = state->matrices[matrix];
        if (previous.rows == previous.columns)
            for (unsigned row = 0; row < previous.rows; ++row)
                set_slot_pivot(state, first + row * (previous.columns + 1), 0);
    }
    if (after > before) {
        unsigned extra = after - before;
        for (unsigned i = total; i-- > first + before;)
            move_slot(state, i + extra, i);
        for (unsigned i = before; i < after; ++i)
            write_value(state, first + i, (Decimal){0, 0});
    } else if (after < before) {
        for (unsigned i = first + before; i < total; ++i)
            move_slot(state, i - before + after, i);
    }
    if (matrix < 5) {
        state->matrices[matrix] = shape;
    } else {
        state->registers = registers;
    }
    return FC_OK;
}

unsigned fc_resize(FeasibleCalculator *state, unsigned registers, unsigned matrix,
                   unsigned rows, unsigned columns)
{
    if (state->run.status != FC_IDLE)
        return FC_STORAGE;
    return resize(state, registers, matrix, rows, columns);
}

static bool matrix_index(const FeasibleCalculator *state, unsigned matrix, unsigned row,
                         unsigned column, unsigned *index)
{
    if (matrix >= 5 || row >= state->matrices[matrix].rows ||
        column >= state->matrices[matrix].columns)
        return false;
    *index = matrix_base(state, matrix) + row * state->matrices[matrix].columns + column;
    return true;
}

unsigned fc_matrix_set(FeasibleCalculator *state, unsigned matrix, unsigned row,
                       unsigned column, Decimal value)
{
    unsigned index;
    if (!matrix_index(state, matrix, row, column, &index) ||
        value.mantissa <= -INT64_C(10000000000) || value.mantissa >= INT64_C(10000000000) ||
        value.scale < -108 || value.scale > 90)
        return FC_DOMAIN;
    write_value(state, index, value);
    return FC_OK;
}

Decimal fc_matrix_get(const FeasibleCalculator *state, unsigned matrix, unsigned row,
                      unsigned column)
{
    unsigned index;
    return matrix_index(state, matrix, row, column, &index)
        ? read_value(state, index) : (Decimal){0, 0};
}

typedef struct {
    const FeasibleCalculator *state;
    unsigned base;
} MatrixRead;

static Decimal read_matrix_slot(const void *context, unsigned index)
{
    const MatrixRead *read = context;
    return read_value(read->state, read->base + index);
}

Decimal fc_matrix_determinant(const FeasibleCalculator *state, unsigned matrix, uint32_t *error)
{
    if (matrix < 5 && state->matrices[matrix].rows &&
        state->matrices[matrix].rows == state->matrices[matrix].columns) {
        MatrixRead read = {state, matrix_base(state, matrix)};
        unsigned order = state->matrices[matrix].rows;
        if (order <= MATRIX_MAX_ORDER) {
            int nonzero;
            return decimal_determinant_read(read_matrix_slot, &read, order, &nonzero, error);
        }
    }
    *error = FC_DOMAIN;
    return (Decimal){0, 0};
}

/* Solve independent RHS columns in a workspace shared by the active stack.
 * A preflight pass checks every output before the retained RHS is modified. */
unsigned fc_matrix_solve(FeasibleCalculator *state, unsigned coefficients, unsigned rhs)
{
    if (coefficients >= 5 || rhs >= 5 || coefficients == rhs)
        return FC_DOMAIN;
    const ArenaMatrix a = state->matrices[coefficients], b = state->matrices[rhs];
    unsigned order = a.rows;
    if (!order || order > MATRIX_RETAINED_MAX_ORDER || order != a.columns ||
        order != b.rows || !b.columns)
        return FC_DOMAIN;

    double factors[order * order];
    double column[MATRIX_RETAINED_MAX_ORDER];
    uint8_t pivots[MATRIX_RETAINED_MAX_ORDER];
    MatrixRead read = {state, matrix_base(state, coefficients)};
    if (matrix_factor_read(factors, read_matrix_slot, &read, order, pivots, 0) != 1)
        return FC_DOMAIN;

    unsigned base = matrix_base(state, rhs);
    for (unsigned write = 0; write < 2; ++write) {
        for (unsigned j = 0; j < b.columns; ++j) {
            for (unsigned row = 0; row < order; ++row)
                column[row] = decimal_to_working(read_value(state, base + row * b.columns + j));
            matrix_solve_column(factors, pivots, order, column);
            for (unsigned row = 0; row < order; ++row) {
                if (!__builtin_isfinite(column[row]))
                    return FC_DOMAIN;
                uint32_t error = 0;
                Decimal value = decimal_from_working(column[row], 0, &error);
                if (error)
                    return FC_DOMAIN;
                if (write)
                    write_value(state, base + row * b.columns + j, value);
            }
        }
    }
    return FC_OK;
}

enum { SNAP_ENTERING = 1, SNAP_LIFT = 2, SNAP_COMPLEX = 4, SNAP_KEEP_IMAG = 8 };

void fc_checkpoint(FeasibleCalculator *state)
{
    RetainedCalculator *snapshot = &state->snapshot;
    const Calculator *calc = state->calc;
#ifndef FEASIBILITY_DECIMAL34
    for (unsigned i = 0; i < 4; ++i) {
        pack_value((uint8_t *)&snapshot->stack[i], calc->stack[i]);
        pack_value((uint8_t *)&snapshot->imaginary[i], calc->imaginary[i]);
    }
    pack_value((uint8_t *)&snapshot->last_x, calc->last_x);
    pack_value((uint8_t *)&snapshot->last_imaginary, calc->last_imaginary);
    snapshot->entry = calc->entry;
#endif
    snapshot->format = calc->fix_digits | (calc->angle_mode << 4);
    snapshot->flags = (calc->entering ? SNAP_ENTERING : 0) |
                      (calc->lift ? SNAP_LIFT : 0) |
                      (calc->complex_mode ? SNAP_COMPLEX : 0) |
                      (calc->retain_imaginary_entry ? SNAP_KEEP_IMAG : 0);
}

bool fc_boot(FeasibleCalculator *state, Calculator *working)
{
    const RetainedCalculator *snapshot = &state->snapshot;
    *working = (Calculator){0};
    state->calc = working;
    state->temporary_view = 0;
    state->user_mode &= 1;
    if (state->result_matrix >= 5)
        state->result_matrix = 0;
    if (state->signature == SNAPSHOT_SIGNATURE && state->registers >= 2 && state->registers <= FC_ARENA_SLOTS &&
        fits(state->program_length, matrix_base(state, 5)) &&
        state->edit_at <= state->program_length && state->run.pc <= state->program_length &&
        state->run.depth <= FC_RETURN_DEPTH && state->run.status <= FC_TIMED_PAUSE &&
#ifdef FEASIBILITY_DECIMAL34
        state->entry_digits <= D34_DIGITS && state->fraction <= state->entry_digits &&
#endif
        state->format <= 2 && (snapshot->format & 15) <= 9 &&
        (snapshot->format >> 4) <= 2 &&
        state->random_seed < MANTISSA_LIMIT && !state->numerical) {
        for (unsigned i = 0; i < 4; ++i) {
            working->stack[i] = unpack_value((const uint8_t *)&snapshot->stack[i]);
            working->imaginary[i] = unpack_value((const uint8_t *)&snapshot->imaginary[i]);
        }
        working->last_x = unpack_value((const uint8_t *)&snapshot->last_x);
        working->last_imaginary = unpack_value((const uint8_t *)&snapshot->last_imaginary);
#ifndef FEASIBILITY_DECIMAL34
        working->entry = snapshot->entry;
#endif
        working->fix_digits = snapshot->format & 15;
        working->angle_mode = snapshot->format >> 4;
        working->entering = !!(snapshot->flags & SNAP_ENTERING);
        working->lift = !!(snapshot->flags & SNAP_LIFT);
        working->complex_mode = !!(snapshot->flags & SNAP_COMPLEX);
        working->retain_imaginary_entry = !!(snapshot->flags & SNAP_KEEP_IMAG);
        return false;
    }
    *state = (FeasibleCalculator){0};
    state->signature = SNAPSHOT_SIGNATURE;
    state->calc = working;
    state->calc->fix_digits = 4;
    state->registers = 20;
    return true;
}

static bool has_operand(unsigned command)
{
    return (command >= FC_LABEL && command <= FC_MATRIX_OP) ||
           (command >= FC_SET_FLAG && command <= FC_TEST_FLAG) ||
           command == FC_DSE || command == FC_ISG || command == FC_TEST ||
           (command >= FC_EXCHANGE_REGISTER && command <= FC_RECALL_DIVIDE) ||
           (command >= FC_MATRIX_STORE_STACK && command <= FC_MATRIX_FILL);
}

static bool supported(unsigned command)
{
    if (command < 10 || (command >= FC_POINT && command <= FC_STORE_RESULT))
        return true;
    switch (command) {
    case ENTER: case EXCHANGE: case CHS: case BACKSPACE: case LAST_X: case CLEAR_X: case EEX:
    case ENTER_IMAGINARY: case EXCHANGE_IMAGINARY: case VIEW_IMAGINARY:
    case TO_RECTANGULAR: case TO_POLAR: case TO_HMS: case TO_HOURS: case TO_RADIANS: case TO_DEGREES:
    case COMBINATION: case PERMUTATION: case INTEGER_PART: case FRACTIONAL_PART: case FACTORIAL:
    case PLUS: case MINUS: case MULTIPLY: case DIVIDE: case SQRT: case POWER: case RECIPROCAL:
    case LN: case LOG: case E_TO_X: case TEN_TO_X: case SQUARE: case PERCENT: case DELTA_PERCENT:
    case SIN: case COS: case TAN: case ASIN: case ACOS: case ATAN:
    case SINH: case COSH: case TANH: case ASINH: case ACOSH: case ATANH: case ABSOLUTE:
        return true;
    default:
        return false;
    }
}

unsigned fc_instruction(const FeasibleCalculator *state, unsigned offset,
                        unsigned *command, unsigned *operand)
{
    if (offset >= state->program_length)
        return 0;
    *command = state->arena[offset];
    unsigned width = 1 + has_operand(*command);
    if (!supported(*command) || width > state->program_length - offset)
        return 0;
    *operand = width == 2 ? state->arena[offset + 1] : 0;
    return width;
}

static unsigned instruction_width(const FeasibleCalculator *state, unsigned offset)
{
    unsigned command, operand;
    return fc_instruction(state, offset, &command, &operand);
}

/* A position is the byte boundary after the displayed line. Zero denotes
 * line 000, which occupies no program bytes. */
static bool previous_line(const FeasibleCalculator *state, unsigned position, unsigned *previous)
{
    unsigned offset = 0;
    *previous = 0;
    while (offset < position) {
        unsigned width = instruction_width(state, offset);
        if (!width)
            return false;
        *previous = offset;
        offset += width;
    }
    return offset == position;
}

static bool line_offset(const FeasibleCalculator *state, unsigned line, unsigned *position)
{
    unsigned offset = 0;
    while (line--) {
        unsigned width = instruction_width(state, offset);
        if (!width)
            return false;
        offset += width;
    }
    *position = offset;
    return true;
}

/* End digit entry while preserving the lift state if no number is pending. */
static void finish_entry(Calculator *calc)
{
    if (calc->entering) {
        calc->entering = 0;
        calc->lift = 1;
    }
}

/* Indirect operands use the magnitude of the truncated integer. */
static unsigned index_magnitude(Decimal value)
{
    if (value.scale == MATRIX_DESCRIPTOR_SCALE)
        return 10000;
    if (!value.mantissa || value.scale < -9)
        return 0;
    if (value.scale > -6)
        return 10000;
    uint64_t magnitude = value.mantissa < 0 ? -value.mantissa : value.mantissa;
    for (int i = value.scale; i < 0; ++i)
        magnitude /= 10;
    return magnitude;
}

static int arena_matrix_index(Decimal value)
{
    unsigned index = index_magnitude(value);
    return index <= FC_MATRIX_DIMENSION_MAX ? (int)index : -1;
}

static unsigned index_label(unsigned value)
{
    if (value < 10)
        return value;
    if (value < 20)
        return FC_DOTTED_LABEL + value - 10;
    if (value < 25)
        return FC_LABEL_A + value - 20;
    return FC_OPERAND_I;
}

static void skip_next(FeasibleCalculator *state)
{
    if (state->run.status == FC_RUNNING)
        state->run.pc += instruction_width(state, state->run.pc);
}

enum { LESS = 1, EQUAL = 2, GREATER = 4 };

#ifndef FEASIBILITY_DECIMAL34
static unsigned compare_numbers(Decimal x, Decimal y)
{
    if (x.mantissa && y.mantissa && x.scale != y.scale &&
        (x.mantissa < 0) == (y.mantissa < 0))
        return (x.scale < y.scale) != (x.mantissa < 0) ? LESS : GREATER;
    if (x.mantissa == y.mantissa)
        return EQUAL;
    return x.mantissa < y.mantissa ? LESS : GREATER;
}

#endif

static unsigned conditional_test(FeasibleCalculator *state, unsigned command, unsigned operand)
{
    static const uint8_t relations[] = {
        LESS | GREATER, GREATER, LESS, EQUAL | GREATER, LESS | EQUAL,
        EQUAL, LESS | GREATER, GREATER, LESS, EQUAL | GREATER,
    };
    if (operand >= sizeof(relations))
        return FC_UNSUPPORTED;
    bool against_zero = command == FC_TEST_ZERO || (command == FC_TEST && operand < 5);
    bool equality = command == FC_TEST_ZERO || (command == FC_TEST &&
                    (operand == 0 || operand == 5 || operand == 6));
    unsigned wanted = command == FC_TEST_ZERO ? EQUAL : command == FC_TEST_LE ? LESS | EQUAL
                                                                                 : relations[operand];
    Calculator *calc = state->calc;
#ifdef FEASIBILITY_DECIMAL34
    const FcStoredValue zero = {0};
    const FcStoredValue *x = &state->snapshot.stack[0];
    const FcStoredValue *y = against_zero ? &zero : &state->snapshot.stack[1];
    unsigned relation;
    if (wide_descriptor(x) || wide_descriptor(y)) {
        if (!equality)
            return FC_MATRIX_TEST_ERROR;
        relation = wide_descriptor(x) && wide_descriptor(y) && x->bytes[0] == y->bytes[0]
                   ? EQUAL : GREATER;
    } else {
        Decimal34 a, b;
        d34_unpack(&a, x);
        d34_unpack(&b, y);
        int order = d34_compare(&a, &b);
        if (!order && equality && calc->complex_mode) {
            d34_unpack(&a, &state->snapshot.imaginary[0]);
            d34_unpack(&b, against_zero ? &zero : &state->snapshot.imaginary[1]);
            order = d34_compare(&a, &b);
        }
        relation = order < 0 ? LESS : order > 0 ? GREATER : EQUAL;
    }
#else
    Decimal x = calc->stack[0], y = against_zero ? (Decimal){0, 0} : calc->stack[1];
    unsigned relation;
    if (x.scale == MATRIX_DESCRIPTOR_SCALE || y.scale == MATRIX_DESCRIPTOR_SCALE) {
        if (!equality)
            return FC_MATRIX_TEST_ERROR;
        relation = x.scale == y.scale && x.mantissa == y.mantissa ? EQUAL : GREATER;
    } else {
        relation = compare_numbers(x, y);
        if (relation == EQUAL && equality && calc->complex_mode) {
            Decimal imag_y = against_zero ? (Decimal){0, 0} : calc->imaginary[1];
            relation = compare_numbers(calc->imaginary[0], imag_y);
        }
    }
#endif
    if (!(wanted & relation))
        skip_next(state);
    calc->lift = 1;
    calc->retain_imaginary_entry = 0;
    return FC_OK;
}

__attribute__((noinline))
static unsigned update_counter(FeasibleCalculator *state, unsigned command, uint8_t *address)
{
    Decimal value = unpack_value(address);
    if (value.scale == MATRIX_DESCRIPTOR_SCALE)
        return FC_MATRIX_TEST_ERROR;

    uint32_t overflow = 0;
    Decimal whole = {0, 0}, fraction = {0, 0};
    if (value.scale >= 0) {
        whole = value;
    } else if (value.scale < -9) {
        fraction = value;
    } else {
        int64_t unit = 1;
        for (int scale = value.scale; scale < 0; ++scale)
            unit *= 10;
        int64_t tail = value.mantissa % unit;
        whole = decimal_from_scaled_integer(value.mantissa - tail, value.scale, &overflow);
        fraction = decimal_from_scaled_integer(tail, value.scale, &overflow);
    }

    if (fraction.mantissa < 0)
        fraction.mantissa = -fraction.mantissa;
    uint64_t fields = fraction.mantissa;
    for (int scale = fraction.scale; scale < -5 && fields; ++scale)
        fields /= 10;
    unsigned limit = fields / 100;
    int step = fields % 100;
    if (!step)
        step = 1;
    if (command == FC_DSE)
        step = -step;
    Decimal updated = decimal_add(whole, decimal_from_scaled_integer(step, 0, &overflow), &overflow);
    if (updated.mantissa < 0)
        fraction.mantissa = -fraction.mantissa;
    pack_value(address, decimal_add(updated, fraction, &overflow));

    bool above = updated.mantissa > 0 && index_magnitude(updated) > limit;
    if (above == (command == FC_ISG))
        skip_next(state);
    return complete_arithmetic(state, overflow);
}

unsigned fc_edit(FeasibleCalculator *state, unsigned command, unsigned operand)
{
    unsigned width = 1 + has_operand(command);
    if (!supported(command) || operand > 255 || state->run.status != FC_IDLE ||
        state->edit_at > state->program_length ||
        !fits(state->program_length + width, matrix_base(state, 5)))
        return FC_STORAGE;
    for (unsigned i = state->program_length; i-- > state->edit_at;)
        state->arena[i + width] = state->arena[i];
    state->arena[state->edit_at++] = command;
    if (width == 2)
        state->arena[state->edit_at++] = operand;
    state->program_length += width;
    state->run = (ProgramRun){0};
    return FC_OK;
}

unsigned fc_delete(FeasibleCalculator *state)
{
    unsigned previous;
    if (state->run.status != FC_IDLE || !previous_line(state, state->edit_at, &previous))
        return FC_PROGRAM;
    unsigned width = state->edit_at - previous;
    if (!width)
        return FC_OK;
    state->program_length -= width;
    for (unsigned i = previous; i < state->program_length; ++i)
        state->arena[i] = state->arena[i + width];
    state->edit_at = previous;
    state->run = (ProgramRun){0};
    return FC_OK;
}

static bool search_label(FeasibleCalculator *state, unsigned label, unsigned *destination)
{
    unsigned offset = state->run.pc, command, operand;
    for (unsigned i = 0; i < state->program_length; ++i) {
        if (offset == state->program_length)
            offset = 0;
        unsigned width = fc_instruction(state, offset, &command, &operand);
        if (!width)
            return false;
        offset += width;
        if (command == FC_LABEL && operand == label) {
            *destination = offset;
            return true;
        }
    }
    return false;
}

#ifdef FEASIBILITY_DECIMAL34
static void append_entry_digit(FeasibleCalculator *state, unsigned digit)
{
    unsigned position = state->entry_digits++;
    unsigned shift = 4 * (position % 2);
    uint8_t *byte = &state->raw_entry[position / 2];
    *byte = (*byte & ~(15u << shift)) | (digit << shift);
}

static void publish_entry(FeasibleCalculator *state)
{
    Decimal34 value = {0};
    unsigned first = 0;
    while (first < state->entry_digits && !fc_entry_digit(state, first))
        ++first;
    if (first < state->entry_digits) {
        int explicit_exponent = state->exponent_negative ? -(int)state->exponent : state->exponent;
        int exponent = (int)state->entry_digits - state->fraction - (int)first - 1 + explicit_exponent;
        if (exponent >= -99) {
            value.exponent = exponent > 99 ? 99 : exponent;
            value.negative = state->negative;
            for (unsigned i = 0; i < D34_DIGITS; ++i)
                value.digit[i] = exponent > 99 ? 9 :
                    first + i < state->entry_digits ? fc_entry_digit(state, first + i) : 0;
        }
    }
    state->calc->stack[0] = (Decimal){0};
    d34_pack(state->snapshot.stack, &value, 0);
}
#else
static void publish_entry(FeasibleCalculator *state)
{
    Calculator *calc = state->calc;
    uint64_t magnitude = calc->entry;
    int exponent = state->exponent_negative ? -(int)state->exponent : state->exponent;
    int scale = exponent - state->fraction;
    if (!magnitude) {
        calc->stack[0] = (Decimal){0, 0};
        return;
    }
    while (magnitude < MIN_MANTISSA) {
        magnitude *= 10;
        --scale;
    }
    if (scale > 90) {
        scale = 90;
        magnitude = MANTISSA_LIMIT - 1;
    }
    int64_t mantissa = magnitude;
    calc->stack[0] = scale < -108 ? (Decimal){0, 0}
        : (Decimal){state->negative ? -mantissa : mantissa, scale};
}
#endif

static void begin_entry(FeasibleCalculator *state)
{
    Calculator *calc = state->calc;
    if (calc->entering)
        return;
    if (calc->lift)
        calculator_lift(calc);
    if (calc->complex_mode && !calc->retain_imaginary_entry)
        calc->imaginary[0] = (Decimal){0, 0};
    calc->entering = 1;
    calc->entry = 0;
    state->entry_digits = state->fraction = state->point = state->negative = 0;
    state->exponent_digits = state->exponent_entry = state->exponent_negative = state->exponent = 0;
}

#ifdef FEASIBILITY_DECIMAL34
static void wide_lift(FeasibleCalculator *state);
#endif

static unsigned numeric_entry(FeasibleCalculator *state, unsigned command)
{
    Calculator *calc = state->calc;
    bool fresh = !calc->entering;
    /* A lift has already preserved the old imaginary X in Y. */
    if (fresh && calc->lift)
        calc->retain_imaginary_entry = 0;
#ifdef FEASIBILITY_DECIMAL34
    if (fresh && calc->lift)
        wide_lift(state);
    if (fresh && calc->complex_mode && !calc->retain_imaginary_entry)
        state->snapshot.imaginary[0] = (FcStoredValue){0};
#endif
    begin_entry(state);
    if (command < 10) {
        if (state->exponent_entry) {
            if (state->exponent_digits < 2) {
                state->exponent = 10 * state->exponent + command;
                ++state->exponent_digits;
            }
        } else if (state->entry_digits <
#ifdef FEASIBILITY_DECIMAL34
                   D34_DIGITS) {
            append_entry_digit(state, command);
#else
                   10) {
            ++state->entry_digits;
            calc->entry = 10 * calc->entry + command;
#endif
            if (state->point)
                ++state->fraction;
        }
    } else if (command == FC_POINT) {
#ifndef FEASIBILITY_DECIMAL34
        if (!state->entry_digits)
            state->entry_digits = 1;
#endif
        state->point = 1;
    } else if (command == EEX) {
        if (fresh) {
#ifdef FEASIBILITY_DECIMAL34
            append_entry_digit(state, 1);
#else
            calc->entry = 1;
            state->entry_digits = 1;
#endif
        }
        state->exponent_entry = 1;
    } else if (command == CHS) {
        if (state->exponent_entry)
            state->exponent_negative ^= 1;
        else
            state->negative ^= 1;
    } else if (state->exponent_entry && state->exponent_digits) {
        state->exponent /= 10;
        --state->exponent_digits;
    } else if (state->exponent_entry) {
        state->exponent_entry = state->exponent_negative = 0;
    } else if (state->point && !state->fraction
#ifndef FEASIBILITY_DECIMAL34
               && state->entry_digits
#endif
    ) {
        state->point = 0;
#ifdef FEASIBILITY_DECIMAL34
        if (!state->entry_digits)
            calc->entering = calc->lift = 0;
#endif
    } else {
#ifndef FEASIBILITY_DECIMAL34
        calc->entry /= 10;
#endif
        if (state->fraction)
            --state->fraction;
        if (state->entry_digits)
            --state->entry_digits;
        if (!state->entry_digits)
            calc->entering = calc->lift = 0;
    }
    publish_entry(state);
    return FC_OK;
}

typedef struct {
    FeasibleCalculator *state;
    unsigned destination;
    unsigned callback_error;
    bool argument_out_of_range;
} UserFunction;

enum { ROOT_ACTIVE = 1, INTEGRAL_ACTIVE = 2, NUMERICAL_INTERRUPTED = 4 };
enum { CALLBACK_STEP_LIMIT = 65536 };

#ifdef FEASIBILITY_DECIMAL34
static bool poll_numerical(FeasibleCalculator *state, bool started)
{
#ifdef FEASIBILITY_BOARD
    if (!fc_board_numerical_poll(started))
        state->numerical |= NUMERICAL_INTERRUPTED;
#else
    (void)started;
#endif
    return !(state->numerical & NUMERICAL_INTERRUPTED);
}

static bool restore_numerical(FeasibleCalculator *state, unsigned outer)
{
    bool interrupted = (state->numerical & NUMERICAL_INTERRUPTED) != 0;
    state->numerical = outer;
    if (interrupted) {
        if (outer)
            state->numerical |= NUMERICAL_INTERRUPTED;
        if (state->run.status == FC_RUNNING)
            state->run.status = FC_PAUSED;
    }
    return interrupted;
}

#else
static int evaluate_program(void *context, double argument, double *value)
{
    UserFunction *function = context;
    FeasibleCalculator *state = function->state;
    ProgramRun saved_run = state->run;
    Calculator saved_calc = *state->calc;
    uint8_t saved_format = state->format, saved_error = state->error;
    uint32_t error = 0;
    Decimal sample = decimal_from_working(argument, 0, &error);
    if (error) {
        function->argument_out_of_range = true;
        return 0;
    }
    for (unsigned i = 0; i < 4; ++i)
        state->calc->stack[i] = sample;
    state->calc->entering = 0;
    state->calc->lift = 1;
    state->calc->complex_mode = 0;
    state->run = (ProgramRun){.pc = function->destination, .status = FC_RUNNING};
    for (unsigned step = 0; state->run.status == FC_RUNNING && step < CALLBACK_STEP_LIMIT; ++step) {
#ifdef FEASIBILITY_BOARD
        if (!fc_board_numerical_poll(false))
            state->numerical |= NUMERICAL_INTERRUPTED;
#endif
        if (state->numerical & NUMERICAL_INTERRUPTED)
            break;
        error = fc_step(state);
        if (error)
            break;
    }
    function->callback_error = error;
    bool success = !error && state->run.status == FC_IDLE &&
                   state->calc->stack[0].scale != MATRIX_DESCRIPTOR_SCALE;
    if (success)
        *value = decimal_to_working(state->calc->stack[0]);
    state->run = saved_run;
    *state->calc = saved_calc;
    state->format = saved_format;
    state->error = saved_error;
    return success;
}

static unsigned numerical_command(FeasibleCalculator *state, unsigned command, unsigned label)
{
    UserFunction function = {.state = state};
    unsigned active = command == FC_SOLVE ? ROOT_ACTIVE : INTEGRAL_ACTIVE;
    unsigned outer = state->numerical;
    if (state->calc->stack[0].scale == MATRIX_DESCRIPTOR_SCALE ||
        state->calc->stack[1].scale == MATRIX_DESCRIPTOR_SCALE)
        return FC_MATRIX_TEST_ERROR;
    if (outer & active)
        return FC_NUMERICAL_NESTING;
    if (!search_label(state, label, &function.destination))
        return FC_LABEL_MISSING;
    state->numerical |= active;
#ifdef FEASIBILITY_BOARD
    if (!outer && !fc_board_numerical_poll(true))
        state->numerical |= NUMERICAL_INTERRUPTED;
#endif
    Calculator *calc = state->calc;
    double x = decimal_to_working(calc->stack[0]), y = decimal_to_working(calc->stack[1]);
    NumericalResult result = command == FC_SOLVE
        ? numerical_root(evaluate_program, &function, y, x, 1e-10, 1e-10, 128)
        : numerical_integral_display(evaluate_program, &function, y, x, state->format,
                                     calc->fix_digits, 512);
    bool interrupted = (state->numerical & NUMERICAL_INTERRUPTED) != 0;
    state->numerical = outer;
    if (interrupted) {
        if (outer)
            state->numerical |= NUMERICAL_INTERRUPTED;
        if (state->run.status == FC_RUNNING)
            state->run.status = FC_PAUSED;
        return FC_OK;
    }
    if (function.callback_error)
        return function.callback_error;
    bool failed = result.status != NUMERICAL_OK;
    bool no_root = command == FC_SOLVE && (result.status == NUMERICAL_NO_CONVERGENCE ||
                                          result.status == NUMERICAL_BUDGET_EXHAUSTED ||
                                          function.argument_out_of_range);
    if (failed && !no_root)
        return FC_DOMAIN;
    uint32_t error = 0;
    Decimal value = decimal_from_working(result.value, 0, &error);
    if (error)
        return FC_DOMAIN;
    calc->last_x = calc->stack[0];
    calc->stack[0] = value;
    calc->stack[1] = decimal_from_working(command == FC_SOLVE ? result.alternate : result.error, 0, &error);
    if (command == FC_SOLVE)
        calc->stack[2] = decimal_from_working(result.residual, 0, &error);
    if (calc->complex_mode)
        for (unsigned i = 0; i < 4; ++i)
            calc->imaginary[i] = (Decimal){0, 0};
    calc->retain_imaginary_entry = 0;
    calc->lift = 1;
    if (no_root) {
        if (state->run.status != FC_RUNNING)
            return FC_NO_ROOT;
        skip_next(state);
    }
    return FC_OK;
}
#endif

static void recall_value(Calculator *calc, Decimal value)
{
    if (calc->lift)
        calculator_lift(calc);
    calc->stack[0] = value;
    if (calc->complex_mode &&
        (calc->lift || !calc->retain_imaginary_entry || value.scale == MATRIX_DESCRIPTOR_SCALE))
        calc->imaginary[0] = (Decimal){0, 0};
    calc->retain_imaginary_entry = 0;
    calc->lift = 1;
}

static unsigned store_random_seed(FeasibleCalculator *state, Decimal x)
{
    if (x.scale == MATRIX_DESCRIPTOR_SCALE)
        return FC_DOMAIN;
    uint64_t seed = x.mantissa < 0 ? -x.mantissa : x.mantissa;
    for (int scale = x.scale; scale < -10 && seed; ++scale)
        seed /= 10;
    state->random_seed = seed;
    return FC_OK;
}

static Decimal random_seed_value(FeasibleCalculator *state, unsigned command)
{
    if (command == FC_RANDOM)
        state->random_seed = (UINT64_C(1574352261) * state->random_seed + UINT64_C(1017980433))
                             % MANTISSA_LIMIT;
    uint32_t error = 0;
    return decimal_from_scaled_integer(state->random_seed, -10, &error);
}

/* Keep classic dispatch helpers available to the classic build without
 * linking their arithmetic into a wide firmware with recursive callbacks. */
#ifdef FEASIBILITY_DECIMAL34
#define FC_CLASSIC_ONLY __attribute__((unused))
#else
#define FC_CLASSIC_ONLY
#endif

static FC_CLASSIC_ONLY unsigned random_value(FeasibleCalculator *state, unsigned command)
{
    Calculator *calc = state->calc;
    if (command == FC_RANDOM_STORE)
        return store_random_seed(state, calc->stack[0]);
    recall_value(calc, random_seed_value(state, command));
    return FC_OK;
}

enum { STAT_N, STAT_X, STAT_XX, STAT_Y, STAT_YY, STAT_XY, STAT_COUNT, STAT_BASE = 2 };

static void statistics_pair(Calculator *calc, Decimal x, Decimal y, bool estimate)
{
    if (calc->lift && !estimate)
        calculator_lift(calc);
    calculator_lift(calc);
    calc->stack[0] = x;
    calc->stack[1] = y;
    if (calc->complex_mode) {
        calc->imaginary[0] = (Decimal){0, 0};
        calc->imaginary[1] = (Decimal){0, 0};
    }
    calc->retain_imaginary_entry = 0;
    calc->lift = 1;
}

static Decimal statistics_difference(Decimal n, Decimal sum, Decimal a, Decimal b)
{
    return decimal_lu_subtract(decimal_lu_product(n, sum), decimal_lu_product(a, b));
}

static Decimal statistics_result(double value, uint32_t *error)
{
    if (value > DBL_MAX || value < -DBL_MAX)
        return decimal_from_scaled_integer(value < 0 ? -1 : 1, 100, error);
    return decimal_from_working(value, 0, error);
}

__attribute__((noinline))
static FC_CLASSIC_ONLY unsigned statistics(FeasibleCalculator *state, unsigned command)
{
    if (state->registers < STAT_BASE + STAT_COUNT)
        return FC_STORAGE;
    Calculator *calc = state->calc;
    if (command == FC_SIGMA_CLEAR) {
        for (unsigned reg = STAT_BASE; reg < STAT_BASE + STAT_COUNT; ++reg)
            write_value(state, reg, (Decimal){0, 0});
        for (unsigned i = 0; i < 4; ++i)
            calc->stack[i] = (Decimal){0, 0};
        return FC_OK;
    }

    Decimal sums[STAT_COUNT];
    for (unsigned reg = 0; reg < STAT_COUNT; ++reg)
        sums[reg] = read_value(state, STAT_BASE + reg);
    Decimal x = calc->stack[0], y = calc->stack[1];
    uint32_t overflow = 0;
    if (command == FC_SIGMA_RECALL) {
        statistics_pair(calc, sums[STAT_X], sums[STAT_Y], false);
        return FC_OK;
    }
    for (unsigned reg = 0; reg < STAT_COUNT; ++reg)
        if (sums[reg].scale == MATRIX_DESCRIPTOR_SCALE)
            return FC_MATRIX_TEST_ERROR;
    if (command == FC_SIGMA_ADD || command == FC_SIGMA_SUBTRACT) {
        if (x.scale == MATRIX_DESCRIPTOR_SCALE || y.scale == MATRIX_DESCRIPTOR_SCALE)
            return FC_MATRIX_TEST_ERROR;
        Decimal terms[] = {{MIN_MANTISSA, -9}, x, decimal_lu_product(x, x),
                           y, decimal_lu_product(y, y), decimal_lu_product(x, y)};
        for (unsigned reg = 0; reg < STAT_COUNT; ++reg) {
            Decimal term = terms[reg];
            if (command == FC_SIGMA_ADD)
                term.mantissa = -term.mantissa;
            sums[reg] = decimal_lu_store(decimal_lu_subtract(sums[reg], term), &overflow);
            write_value(state, STAT_BASE + reg, sums[reg]);
        }
        calc->last_x = x;
        calc->stack[0] = sums[STAT_N];
        if (calc->complex_mode)
            calc->last_imaginary = calc->imaginary[0];
        calc->lift = 0;
        calc->retain_imaginary_entry = 0;
        return complete_arithmetic(state, overflow);
    }

    Decimal n = sums[STAT_N], sx = sums[STAT_X], sy = sums[STAT_Y];
    if (!n.mantissa)
        return FC_STATISTICS_ERROR;
    if (command == FC_MEAN) {
        Decimal mean_x = decimal_divide(sx, n, &overflow);
        Decimal mean_y = decimal_divide(sy, n, &overflow);
        statistics_pair(calc, mean_x, mean_y, false);
        return complete_arithmetic(state, overflow);
    }
    double count = decimal_to_working(n);
    if (count <= 1)
        return FC_STATISTICS_ERROR;
    double m = decimal_to_working(statistics_difference(n, sums[STAT_XX], sx, sx));
    double v = decimal_to_working(statistics_difference(n, sums[STAT_YY], sy, sy));
    double first, second;
    if (command == FC_STDDEV) {
        if (m < 0 || v < 0)
            return FC_STATISTICS_ERROR;
        double divisor = count * (count - 1);
        first = decimal_working_sqrt(m / divisor);
        second = decimal_working_sqrt(v / divisor);
    } else {
        if (!m)
            return FC_STATISTICS_ERROR;
        double p = decimal_to_working(statistics_difference(n, sums[STAT_XY], sx, sy));
        double slope = p / m;
        double intercept = (decimal_to_working(sy) - slope * decimal_to_working(sx)) / count;
        if (command == FC_REGRESSION) {
            first = intercept;
            second = slope;
        } else {
            if (m <= 0 || v <= 0 || x.scale == MATRIX_DESCRIPTOR_SCALE)
                return FC_STATISTICS_ERROR;
            first = intercept + slope * decimal_to_working(x);
            second = p / decimal_working_sqrt(m) / decimal_working_sqrt(v);
        }
    }
    if (first != first || second != second)
        return FC_STATISTICS_ERROR;
    if (command == FC_ESTIMATE) {
        calc->last_x = x;
        if (calc->complex_mode)
            calc->last_imaginary = (Decimal){0, 0};
    }
    Decimal result_x = statistics_result(first, &overflow);
    Decimal result_y = statistics_result(second, &overflow);
    statistics_pair(calc, result_x, result_y, command == FC_ESTIMATE);
    return complete_arithmetic(state, overflow);
}

static void matrix_value_result(Calculator *calc, Decimal value, bool drop)
{
    calc->last_x = calc->stack[0];
    calc->stack[0] = value;
    if (drop) {
        calc->stack[1] = calc->stack[2];
        calc->stack[2] = calc->stack[3];
    }
    if (calc->complex_mode) {
        calc->last_imaginary = calc->imaginary[0];
        calc->imaginary[0] = (Decimal){0, 0};
        if (drop) {
            calc->imaginary[1] = calc->imaginary[2];
            calc->imaginary[2] = calc->imaginary[3];
        }
    }
    calc->retain_imaginary_entry = 0;
    calc->lift = 1;
}

static Decimal dimension_number(unsigned value)
{
    if (!value)
        return (Decimal){0, 0};
    if (value < 10)
        return (Decimal){(int64_t)value * 1000000000, -9};
    if (value < 100)
        return (Decimal){(int64_t)value * 100000000, -8};
    if (value < 1000)
        return (Decimal){(int64_t)value * 10000000, -7};
    return (Decimal){(int64_t)value * 1000000, -6};
}

static unsigned matrix_transpose(FeasibleCalculator *state, unsigned matrix)
{
    ArenaMatrix shape = state->matrices[matrix];
    unsigned size = cells(shape);
    unsigned base = matrix_base(state, matrix);
    uint8_t visited[(FC_ARENA_BYTES / FC_VALUE_BYTES + 7) / 8] = {0};
    for (unsigned start = 0; start < size; ++start) {
        if (visited[start / 8] & (1u << (start % 8)))
            continue;
        unsigned cell = start;
        Decimal carry = read_value(state, base + cell);
        do {
            visited[cell / 8] |= 1u << (cell % 8);
            unsigned next = (cell % shape.columns) * shape.rows + cell / shape.columns;
            Decimal saved = read_value(state, base + next);
            write_value(state, base + next, carry);
            carry = saved;
            cell = next;
        } while (cell != start);
    }
    state->matrices[matrix] = (ArenaMatrix){shape.columns, shape.rows};
    state->calc->lift = 1;
    return FC_OK;
}

/* MATRIX 2 maps [Re; Im] to [Re -Im; Im Re]. MATRIX 3 keeps the
 * left half of the block. Both move cells in the retained arena. */
__attribute__((noinline))
static unsigned matrix_block_form(FeasibleCalculator *state, unsigned matrix, bool expand)
{
    ArenaMatrix shape = state->matrices[matrix];
    unsigned rows = shape.rows, columns = shape.columns;
    if ((expand ? rows : columns) & 1u)
        return FC_MATRIX_ARGUMENT;
    unsigned base = matrix_base(state, matrix);
    unsigned width = expand ? 2 * columns : columns / 2;
    if (expand) {
        unsigned error = resize(state, state->registers, matrix, rows, width);
        if (error)
            return error;
        /* Spread the original rows before reading their partner rows. */
        for (unsigned row = rows; row--;)
            for (unsigned column = 0; column < columns; ++column)
                write_value(state, base + row * width + column,
                            read_value(state, base + row * columns + column));
        unsigned half = rows / 2;
        for (unsigned row = 0; row < rows; ++row) {
            unsigned partner = row < half ? row + half : row - half;
            for (unsigned column = 0; column < columns; ++column) {
                Decimal value = read_value(state, base + partner * width + column);
                if (row < half)
                    value.mantissa = -value.mantissa;
                write_value(state, base + row * width + columns + column, value);
            }
        }
    } else {
        for (unsigned row = 0; row < rows; ++row)
            for (unsigned column = 0; column < width; ++column)
                write_value(state, base + row * width + column,
                            read_value(state, base + row * columns + column));
        resize(state, state->registers, matrix, rows, width);
    }
    state->calc->lift = 1;
    return FC_OK;
}

static bool is_matrix_descriptor(Decimal value)
{
    return value.scale == MATRIX_DESCRIPTOR_SCALE && value.mantissa >= 0 && value.mantissa < 5;
}

/* The replacement is ten decimal places below the reference exponent,
 * with 1e-99 as the minimum. */
static Decimal substitute_pivot(Decimal entry)
{
    int scale = entry.mantissa ? entry.scale - 10 : -108;
    return (Decimal){MIN_MANTISSA, scale < -108 ? -108 : scale};
}

static bool larger_pivot(Decimal a, Decimal b)
{
    if (!a.mantissa)
        return false;
    if (!b.mantissa)
        return true;
    if (a.scale != b.scale)
        return a.scale > b.scale;
    int64_t left = a.mantissa < 0 ? -a.mantissa : a.mantissa;
    int64_t right = b.mantissa < 0 ? -b.mantissa : b.mantissa;
    return left > right;
}

static Decimal update_lu_cell(FeasibleCalculator *state, unsigned base, unsigned order,
                              unsigned row, unsigned column, unsigned terms,
                              Decimal *reference, uint32_t *overflow)
{
    Decimal entry = read_value(state, base + row * order + column);
    Decimal negative_dot = {0, 0};
    *reference = entry;
    for (unsigned k = 0; k < terms; ++k) {
        FC_PROGRESS();
        Decimal upper = read_value(state, base + k * order + column);
        Decimal lower = read_value(state, base + row * order + k);
        Decimal product = decimal_lu_product(upper, lower);
        negative_dot = decimal_lu_subtract(negative_dot, product);
        if (!entry.mantissa && larger_pivot(upper, *reference))
            *reference = upper;
    }
    negative_dot.mantissa = -negative_dot.mantissa;
    return decimal_lu_store(decimal_lu_subtract(entry, negative_dot), overflow);
}

/* Factor the retained result in place, visiting the entries of each
 * pivot column before swapping rows and computing the rest of U. */
static void factor_result(FeasibleCalculator *state, unsigned base, unsigned order,
                              uint32_t *overflow)
{
    for (unsigned k = 0; k < order; ++k) {
        FC_PROGRESS();
        unsigned pivot = k;
        Decimal best = {0, 0}, pivot_reference = {0, 0};
        for (unsigned row = k; row < order; ++row) {
            Decimal reference;
            Decimal value = update_lu_cell(state, base, order, row, k, k,
                                           &reference, overflow);
            write_value(state, base + row * order + k, value);
            if (row == k || larger_pivot(value, best)) {
                best = value;
                pivot = row;
                pivot_reference = reference;
            }
        }
        if (pivot != k) {
            for (unsigned col = 0; col < order; ++col) {
                unsigned a = base + k * order + col, b = base + pivot * order + col;
                Decimal tmp = read_value(state, a);
                move_slot(state, a, b);
                write_value(state, b, tmp);
            }
        }
        if (!best.mantissa) {
            best = substitute_pivot(pivot_reference);
            write_value(state, base + k * order + k, best);
        }
        set_slot_pivot(state, base + k * (order + 1), pivot + 1);
        for (unsigned col = k + 1; col < order; ++col) {
            Decimal reference;
            Decimal upper = update_lu_cell(state, base, order, k, col, k,
                                           &reference, overflow);
            write_value(state, base + k * order + col, upper);
        }
        for (unsigned row = k + 1; row < order; ++row) {
            unsigned slot = base + row * order + k;
            write_value(state, slot, decimal_divide(read_value(state, slot), best, overflow));
        }
    }
}

/* Resize first, since growing an earlier matrix can move the source. */
static unsigned copy_matrix_result(FeasibleCalculator *state, unsigned source, unsigned dest)
{
    ArenaMatrix shape = state->matrices[source];
    unsigned error = resize(state, state->registers, dest, shape.rows, shape.columns);
    if (error)
        return error;
    if (source != dest) {
        unsigned from = matrix_base(state, source), to = matrix_base(state, dest);
        for (unsigned i = 0; i < cells(shape); ++i)
            move_slot(state, to + i, from + i);
    }
    return FC_OK;
}

static void swap_slots(FeasibleCalculator *state, unsigned a, unsigned b)
{
    Decimal saved = read_value(state, a);
    move_slot(state, a, b);
    write_value(state, b, saved);
}

/* Invert U in descending column order, which leaves the coefficients
 * for the next column intact. The lower triangle still contains L. */
static void invert_upper(FeasibleCalculator *state, unsigned base, unsigned order,
                         uint32_t *overflow)
{
    for (unsigned column = order; column--;) {
        unsigned diagonal = base + column * (order + 1);
        Decimal value = decimal_divide(dimension_number(1), read_value(state, diagonal), overflow);
        write_value(state, diagonal, value);
        for (unsigned row = column; row--;) {
            Decimal rhs = {0, 0};
            for (unsigned k = row + 1; k <= column; ++k) {
                Decimal upper = read_value(state, base + row * order + k);
                Decimal inverse = read_value(state, base + k * order + column);
                rhs = decimal_lu_subtract(rhs, decimal_lu_product(upper, inverse));
            }
            Decimal divisor = read_value(state, base + row * (order + 1));
            value = decimal_lu_divide(rhs, divisor, overflow);
            write_value(state, base + row * order + column, value);
        }
    }
}

/* Solve X L = inverse(U). Only the current column of L needs scratch
 * storage before it is overwritten by the corresponding column of X. */
static void solve_unit_lower(FeasibleCalculator *state, unsigned base, unsigned order,
                             uint32_t *overflow)
{
    Decimal lower[FC_STOCK_MATRIX_ORDER];
    for (unsigned column = order; column--;) {
        for (unsigned k = column + 1; k < order; ++k)
            lower[k] = read_value(state, base + k * order + column);
        for (unsigned row = 0; row < order; ++row) {
            Decimal dot = {0, 0};
            for (unsigned k = column + 1; k < order; ++k) {
                Decimal part = read_value(state, base + row * order + k);
                dot = decimal_lu_subtract(dot, decimal_lu_product(part, lower[k]));
            }
            dot.mantissa = -dot.mantissa;
            unsigned slot = base + row * order + column;
            Decimal rhs = row <= column ? read_value(state, slot) : (Decimal){0, 0};
            write_value(state, slot, decimal_lu_store(decimal_lu_subtract(rhs, dot), overflow));
        }
    }
}

__attribute__((noinline))
static FC_CLASSIC_ONLY unsigned matrix_inverse(FeasibleCalculator *state)
{
    Calculator *calc = state->calc;
    Decimal operand = calc->stack[0];
    if (!is_matrix_descriptor(operand))
        return FC_DOMAIN;
    unsigned source = operand.mantissa, dest = state->result_matrix;
    ArenaMatrix shape = state->matrices[source];
    unsigned order = shape.rows;
    if (order != shape.columns || !order)
        return FC_MATRIX_ARGUMENT;
    if (order > FC_STOCK_MATRIX_ORDER)
        return FC_UNSUPPORTED;
    if (order == 1 && !read_value(state, matrix_base(state, source)).mantissa)
        return FC_DOMAIN;
    unsigned error = copy_matrix_result(state, source, dest);
    if (error)
        return error;
    unsigned base = matrix_base(state, dest);
    uint32_t overflow = 0;
    if (order > 1 && !fc_matrix_is_factored(state, dest))
        factor_result(state, base, order, &overflow);

    uint8_t pivots[FC_STOCK_MATRIX_ORDER];
    for (unsigned row = 0; row < order; ++row) {
        unsigned diagonal = base + row * (order + 1);
        unsigned pivot = pivot_row(state, diagonal, row);
        if (pivot < row || pivot >= order || !read_value(state, diagonal).mantissa)
            return FC_DOMAIN;
        pivots[row] = pivot;
    }
    invert_upper(state, base, order, &overflow);
    solve_unit_lower(state, base, order, &overflow);
    for (unsigned col = order; col--;) {
        if (col == pivots[col])
            continue;
        for (unsigned row = 0; row < order; ++row)
            swap_slots(state, base + row * order + col, base + row * order + pivots[col]);
    }

    matrix_value_result(calc, (Decimal){dest, MATRIX_DESCRIPTOR_SCALE}, false);
    return complete_arithmetic(state, overflow);
}

__attribute__((noinline))
static unsigned matrix_determinant_command(FeasibleCalculator *state, Decimal operand)
{
    unsigned matrix = operand.mantissa, dest = state->result_matrix;
    ArenaMatrix shape = state->matrices[matrix];
    unsigned order = shape.rows;
    if (order != shape.columns)
        return FC_MATRIX_ARGUMENT;
    if (order > FC_STOCK_MATRIX_ORDER)
        return FC_UNSUPPORTED;

    unsigned error = copy_matrix_result(state, matrix, dest);
    if (error)
        return error;
    unsigned base = matrix_base(state, dest);

    uint32_t overflow = 0;
    Decimal result = order ? read_value(state, base) : dimension_number(1);
    if (order >= 2) {
        if (!fc_matrix_is_factored(state, dest))
            factor_result(state, base, order, &overflow);
        result = read_value(state, base);
        for (unsigned i = 0; i < order; ++i) {
            unsigned diagonal = base + i * (order + 1);
            if (i)
                result = decimal_lu_product(result, read_value(state, diagonal));
            if (pivot_row(state, diagonal, i) != i)
                result.mantissa = -result.mantissa;
        }
        result = decimal_lu_store(result, &overflow);
    }
    matrix_value_result(state->calc, result, false);
    return complete_arithmetic(state, overflow);
}

static unsigned matrix_norm(FeasibleCalculator *state, unsigned operation)
{
    Calculator *calc = state->calc;
    Decimal operand = calc->stack[0], result = {0, 0};
    uint32_t overflow = 0;
    if (is_matrix_descriptor(operand)) {
        unsigned matrix = operand.mantissa;
        ArenaMatrix shape = state->matrices[matrix];
        MatrixRead read = {state, matrix_base(state, matrix)};
        if (operation == 8) {
            result = decimal_euclidean_norm_read(read_matrix_slot, &read, cells(shape), &overflow);
        } else {
            for (unsigned row = 0; row < shape.rows; ++row) {
                Decimal sum = decimal_absolute_sum_read(read_matrix_slot, &read,
                                                        shape.columns, &overflow);
                if (larger_pivot(sum, result))
                    result = sum;
                read.base += shape.columns;
            }
        }
        matrix_value_result(calc, result, false);
    } else {
        if (operand.scale < -108 || operand.scale > 90)
            return FC_DOMAIN;
        result = operand;
        if (result.mantissa < 0)
            result.mantissa = -result.mantissa;
        calc->last_x = operand;
        if (calc->complex_mode)
            calc->last_imaginary = calc->imaginary[0];
        calc->stack[0] = result;
        calc->lift = 1;
    }
    return complete_arithmetic(state, overflow);
}

static unsigned matrix_product(FeasibleCalculator *state, bool transpose, bool residual);

__attribute__((noinline))
static unsigned matrix_operation(FeasibleCalculator *state, unsigned operation)
{
    Calculator *calc = state->calc;
    if (operation == 0) {
        for (unsigned matrix = 5; matrix--;)
            resize(state, state->registers, matrix, 0, 0);
    } else if (operation == 1 && state->registers >= 2) {
        write_value(state, 0, dimension_number(1));
        write_value(state, 1, dimension_number(1));
    } else if (operation == 5 || operation == 6) {
        return matrix_product(state, operation == 5, operation == 6);
    } else if (operation == 7 || operation == 8) {
        return matrix_norm(state, operation);
    } else if ((operation >= 2 && operation <= 4) || operation == 9) {
        Decimal x = calc->stack[0];
        if (!is_matrix_descriptor(x))
            return FC_MATRIX_ARGUMENT;
        unsigned matrix = x.mantissa;
        if (operation < 4)
            return matrix_block_form(state, matrix, operation == 2);
        if (operation == 4)
            return matrix_transpose(state, matrix);
        return matrix_determinant_command(state, x);
    } else {
        return FC_UNSUPPORTED;
    }
    calc->lift = 1;
    return FC_OK;
}

static unsigned matrix_command(FeasibleCalculator *state, unsigned command, unsigned matrix)
{
    Calculator *calc = state->calc;
    bool element = command == FC_MATRIX_STORE || command == FC_MATRIX_RECALL;
    bool advance = element && (matrix & FC_MATRIX_USER);
    if (element)
        matrix &= ~FC_MATRIX_USER;
    if (command == FC_MATRIX_OP)
        return matrix_operation(state, matrix);
    if (matrix >= 5) {
        return FC_DOMAIN;
    } else if (command == FC_RESULT) {
        state->result_matrix = matrix;
    } else if (command == FC_RECALL_RESULT || command == FC_MATRIX_DESCRIPTOR) {
        recall_value(calc, (Decimal){matrix, MATRIX_DESCRIPTOR_SCALE});
    } else if (command == FC_MATRIX_DIMENSIONS) {
        recall_value(calc, dimension_number(state->matrices[matrix].rows));
        recall_value(calc, dimension_number(state->matrices[matrix].columns));
    } else if (command == FC_DIM) {
        int columns = arena_matrix_index(calc->stack[0]);
        int rows = columns ? arena_matrix_index(calc->stack[1]) : 0;
        if (columns < 0 || rows < 0)
            return FC_DOMAIN;
        if (!rows)
            columns = 0;
        unsigned error = resize(state, state->registers, matrix, rows, columns);
        if (error)
            return error;
    } else if (command == FC_MATRIX_FILL) {
        if (calc->stack[0].scale == MATRIX_DESCRIPTOR_SCALE)
            return FC_DOMAIN;
        unsigned base = matrix_base(state, matrix);
        unsigned end = base + cells(state->matrices[matrix]);
        for (unsigned index = base; index < end; ++index)
            write_value(state, index, calc->stack[0]);
    } else if (command == FC_MATRIX_STORE_STACK || command == FC_MATRIX_RECALL_STACK) {
        int row = arena_matrix_index(calc->stack[1]);
        int column = arena_matrix_index(calc->stack[0]);
        unsigned index;
        if (row <= 0 || column <= 0 || !matrix_index(state, matrix, row - 1, column - 1, &index))
            return FC_BAD_ADDRESS;
        unsigned drop = command == FC_MATRIX_STORE_STACK ? 2 : 1;
        Decimal value = drop == 2 ? calc->stack[2] : read_value(state, index);
        if (value.scale == MATRIX_DESCRIPTOR_SCALE)
            return FC_DOMAIN;
        if (drop == 2)
            write_value(state, index, value);
        calc->stack[0] = value;
        calc->stack[1] = calc->stack[1 + drop];
        calc->stack[2] = calc->stack[3];
        if (calc->complex_mode) {
            calc->imaginary[0] = drop == 2 ? calc->imaginary[2] : (Decimal){0, 0};
            calc->imaginary[1] = calc->imaginary[1 + drop];
            calc->imaginary[2] = calc->imaginary[3];
        }
        calc->retain_imaginary_entry = 0;
    } else {
        if (state->registers < 2)
            return FC_DOMAIN;
        Decimal row_value = read_value(state, 0);
        Decimal column_value = read_value(state, 1);
        int row = arena_matrix_index(row_value);
        int column = arena_matrix_index(column_value);
        unsigned index;
        if (row <= 0 || column <= 0 || !matrix_index(state, matrix, row - 1, column - 1, &index))
            return FC_BAD_ADDRESS;
        if (command == FC_MATRIX_STORE) {
            if (calc->stack[0].scale == MATRIX_DESCRIPTOR_SCALE)
                return FC_DOMAIN;
            write_value(state, index, calc->stack[0]);
        } else {
            recall_value(calc, read_value(state, index));
        }
        if (advance) {
            ArenaMatrix shape = state->matrices[matrix];
            if (++column > shape.columns) {
                column = 1;
                if (++row > shape.rows) {
                    row = 1;
                    if (state->run.status == FC_RUNNING) {
                        unsigned ignored_command, ignored_operand;
                        state->run.pc += fc_instruction(state, state->run.pc,
                                                        &ignored_command, &ignored_operand);
                    }
                }
                write_value(state, 0, matrix_updated_index(row_value, row));
            }
            write_value(state, 1, matrix_updated_index(column_value, column));
        }
    }
    calc->lift = 1;
    return FC_OK;
}

__attribute__((noinline))
static unsigned register_arithmetic(FeasibleCalculator *state, unsigned command,
                                    uint8_t *address, bool matrix_element)
{
    Calculator *calc = state->calc;
    Decimal x = calc->stack[0], stored = unpack_value(address);
    if (command == FC_EXCHANGE_REGISTER) {
        if (matrix_element && x.scale == MATRIX_DESCRIPTOR_SCALE)
            return FC_DOMAIN;
        pack_value(address, x);
        calc->stack[0] = stored;
    } else {
        if (x.scale == MATRIX_DESCRIPTOR_SCALE || stored.scale == MATRIX_DESCRIPTOR_SCALE)
            return FC_MATRIX_TEST_ERROR;
        bool store = command <= FC_STORE_DIVIDE;
        unsigned operation = command - (store ? FC_STORE_ADD : FC_RECALL_ADD);
        Decimal left = store ? stored : x, right = store ? x : stored;
        uint32_t overflow = 0;
        Decimal result;
        if (operation == 3) {
            if (!right.mantissa)
                return FC_DIVIDE_ZERO;
            result = decimal_divide(left, right, &overflow);
        } else if (operation == 2) {
            result = decimal_multiply(left, right, &overflow);
        } else {
            if (operation == 1)
                right.mantissa = -right.mantissa;
            result = decimal_add(left, right, &overflow);
        }
        if (store)
            pack_value(address, result);
        else
            calc->stack[0] = result;
        complete_arithmetic(state, overflow);
    }
    calc->retain_imaginary_entry = 0;
    calc->lift = 1;
    return FC_OK;
}

/* Both substitutions write their settled ten-digit values into RESULT.
 * The dot product keeps its guard digits until the cell is stored. */
static void substitute_rhs(FeasibleCalculator *state, unsigned lu, unsigned result,
                           unsigned order, unsigned columns, bool backward,
                           uint32_t *overflow)
{
    for (unsigned i = 0; i < order; ++i) {
        unsigned row = backward ? order - 1 - i : i;
        unsigned first = backward ? row + 1 : 0;
        unsigned end = backward ? order : row;
        Decimal pivot = read_value(state, lu + row * (order + 1));
        for (unsigned column = 0; column < columns; ++column) {
            Decimal dot = {0, 0};
            for (unsigned k = first; k < end; ++k) {
                Decimal factor = read_value(state, lu + row * order + k);
                Decimal value = read_value(state, result + k * columns + column);
                dot = decimal_lu_subtract(dot, decimal_lu_product(factor, value));
            }
            dot.mantissa = -dot.mantissa;
            unsigned index = result + row * columns + column;
            Decimal value = decimal_lu_subtract(read_value(state, index), dot);
            value = backward ? decimal_lu_divide(value, pivot, overflow)
                             : decimal_lu_store(value, overflow);
            write_value(state, index, value);
        }
    }
}

__attribute__((noinline))
static FC_CLASSIC_ONLY unsigned matrix_divide(FeasibleCalculator *state)
{
    Calculator *calc = state->calc;
    Decimal x = calc->stack[0], y = calc->stack[1];
    if (!is_matrix_descriptor(x) || !is_matrix_descriptor(y))
        return FC_MATRIX_ARGUMENT;
    unsigned source = x.mantissa, rhs = y.mantissa, dest = state->result_matrix;
    ArenaMatrix coefficient = state->matrices[source], target = state->matrices[rhs];
    unsigned order = coefficient.rows, columns = target.columns;
    if (!order || order != coefficient.columns || order != target.rows ||
        dest == source || !columns)
        return FC_MATRIX_ARGUMENT;
    if (order > FC_STOCK_MATRIX_ORDER)
        return FC_UNSUPPORTED;

    bool factored = fc_matrix_is_factored(state, source);
    if (factored || order == 1) {
        unsigned base = matrix_base(state, source);
        for (unsigned row = 0; row < order; ++row) {
            unsigned diagonal = base + row * (order + 1);
            unsigned pivot = pivot_row(state, diagonal, row);
            if (pivot < row || pivot >= order || !read_value(state, diagonal).mantissa)
                return FC_DOMAIN;
        }
    }

    /* Preserve an ordinary coefficient used as the RHS before factoring it. */
    unsigned error = copy_matrix_result(state, rhs, dest);
    if (error)
        return error;
    unsigned lu = matrix_base(state, source), result = matrix_base(state, dest);
    uint32_t overflow = 0;
    if (order > 1 && !factored)
        factor_result(state, lu, order, &overflow);

    for (unsigned row = 0; row < order; ++row) {
        unsigned pivot = pivot_row(state, lu + row * (order + 1), row);
        if (pivot == row)
            continue;
        for (unsigned column = 0; column < columns; ++column)
            swap_slots(state, result + row * columns + column, result + pivot * columns + column);
    }
    substitute_rhs(state, lu, result, order, columns, false, &overflow);
    substitute_rhs(state, lu, result, order, columns, true, &overflow);
    matrix_value_result(calc, (Decimal){dest, MATRIX_DESCRIPTOR_SCALE}, true);
    return complete_arithmetic(state, overflow);
}

static Decimal matrix_working_dot(const MatrixRead *a, const MatrixRead *b, unsigned terms,
                                  unsigned left_stride, unsigned right_stride,
                                  const Decimal *residual, uint32_t *overflow)
{
    Decimal dot = {0, 0};
    for (unsigned k = 0; k < terms; ++k) {
        FC_PROGRESS();
        Decimal left = read_matrix_slot(a, k * left_stride);
        Decimal right = read_matrix_slot(b, k * right_stride);
        dot = decimal_lu_subtract(dot, decimal_lu_product(left, right));
    }
    dot.mantissa = -dot.mantissa;
    if (residual)
        dot = decimal_lu_subtract(*residual, dot);
    return decimal_lu_store(dot, overflow);
}

__attribute__((noinline))
static unsigned matrix_product(FeasibleCalculator *state, bool transpose, bool residual)
{
    Calculator *calc = state->calc;
    Decimal x = calc->stack[0], y = calc->stack[1];
    unsigned dest = state->result_matrix;
    if (!is_matrix_descriptor(x) || !is_matrix_descriptor(y) ||
        dest == x.mantissa || dest == y.mantissa)
        return FC_MATRIX_ARGUMENT;
    ArenaMatrix left = state->matrices[y.mantissa], right = state->matrices[x.mantissa];
    unsigned rows = transpose ? left.columns : left.rows;
    unsigned terms = transpose ? left.rows : left.columns;
    if (terms != right.rows)
        return FC_MATRIX_ARGUMENT;
    if (residual && (state->matrices[dest].rows != rows ||
                     state->matrices[dest].columns != right.columns))
        return FC_MATRIX_ARGUMENT;

    unsigned error = resize(state, state->registers, dest, rows, right.columns);
    if (error)
        return error;
    unsigned left_base = matrix_base(state, y.mantissa);
    unsigned right_base = matrix_base(state, x.mantissa);
    unsigned dest_base = matrix_base(state, dest);
    unsigned row_step = transpose ? 1 : left.columns;
    unsigned left_stride = transpose ? left.columns : 1;
    uint32_t overflow = 0;
    for (unsigned row = 0; row < rows; ++row) {
        MatrixRead a = {state, left_base + row * row_step};
        for (unsigned column = 0; column < right.columns; ++column) {
            unsigned index = dest_base + row * right.columns + column;
            MatrixRead b = {state, right_base + column};
            Decimal entry = residual ? read_value(state, index) : (Decimal){0, 0};
            Decimal value = transpose || residual
                ? matrix_working_dot(&a, &b, terms, left_stride, right.columns,
                                     residual ? &entry : 0, &overflow)
                : decimal_dot_read(read_matrix_slot, &a, &b, terms, 1,
                                   right.columns, 0, &overflow);
            write_value(state, index, value);
        }
    }
    matrix_value_result(calc, (Decimal){dest, MATRIX_DESCRIPTOR_SCALE}, true);
    return complete_arithmetic(state, overflow);
}

__attribute__((noinline))
static FC_CLASSIC_ONLY unsigned matrix_arithmetic(FeasibleCalculator *state, unsigned command)
{
    Calculator *calc = state->calc;
    Decimal x = calc->stack[0], y = calc->stack[1];
    bool x_matrix = x.scale == MATRIX_DESCRIPTOR_SCALE;
    bool y_matrix = y.scale == MATRIX_DESCRIPTOR_SCALE;
    if ((x_matrix && !is_matrix_descriptor(x)) || (y_matrix && !is_matrix_descriptor(y)))
        return FC_DOMAIN;
    if (command == MULTIPLY && x_matrix && y_matrix)
        return matrix_product(state, false, false);

    unsigned dest = state->result_matrix;
    ArenaMatrix left = state->matrices[y_matrix ? y.mantissa : x.mantissa];
    ArenaMatrix right = state->matrices[x_matrix ? x.mantissa : y.mantissa];
    if (left.rows != right.rows || left.columns != right.columns)
        return FC_MATRIX_ARGUMENT;
    unsigned error = resize(state, state->registers, dest, left.rows, left.columns);
    if (error)
        return error;

    unsigned left_base = y_matrix ? matrix_base(state, y.mantissa) : 0;
    unsigned right_base = x_matrix ? matrix_base(state, x.mantissa) : 0;
    unsigned dest_base = matrix_base(state, dest);
    uint32_t overflow = 0;
    for (unsigned cell = 0; cell < cells(left); ++cell) {
        Decimal a = y_matrix ? read_value(state, left_base + cell) : y;
        Decimal b = x_matrix ? read_value(state, right_base + cell) : x;
        if (command == MINUS)
            b.mantissa = -b.mantissa;
        Decimal value = command == MULTIPLY ? decimal_multiply(a, b, &overflow)
                                            : decimal_add(a, b, &overflow);
        write_value(state, dest_base + cell, value);
    }
    matrix_value_result(calc, (Decimal){dest, MATRIX_DESCRIPTOR_SCALE}, true);
    return complete_arithmetic(state, overflow);
}

static FC_CLASSIC_ONLY void rotate_stack(Decimal stack[4], unsigned step)
{
    Decimal x = stack[0];
    unsigned slot = 0;
    for (unsigned i = 0; i < 3; ++i) {
        unsigned next = (slot + step) & 3u;
        stack[slot] = stack[next];
        slot = next;
    }
    stack[slot] = x;
}

__attribute__((noinline))
static FC_CLASSIC_ONLY unsigned register_command(FeasibleCalculator *state, unsigned command, unsigned operand)
{
    Calculator *calc = state->calc;
    bool arithmetic = command >= FC_EXCHANGE_REGISTER;
    bool indirect = operand == FC_OPERAND_INDIRECT;
    bool matrix_operand = arithmetic && operand >= FC_REGISTER_MATRIX &&
                          operand < FC_REGISTER_MATRIX + 5;
    if (indirect) {
        Decimal index = unpack_value(state->index_register);
        if (is_matrix_descriptor(index)) {
            if (command == FC_STORE || command == FC_RECALL)
                return matrix_command(state, command == FC_STORE ? FC_MATRIX_STORE : FC_MATRIX_RECALL,
                                      index.mantissa | (state->user_mode ? FC_MATRIX_USER : 0));
            if (!arithmetic)
                return FC_BAD_ADDRESS;
            matrix_operand = true;
            operand = FC_REGISTER_MATRIX + index.mantissa;
        } else {
            operand = index_magnitude(index);
            if (operand >= state->registers)
                return FC_BAD_ADDRESS;
        }
    }
    if (matrix_operand) {
        if (state->registers < 2)
            return FC_DOMAIN;
        int row = arena_matrix_index(read_value(state, 0));
        int column = arena_matrix_index(read_value(state, 1));
        unsigned index;
        if (row <= 0 || column <= 0 ||
            !matrix_index(state, operand - FC_REGISTER_MATRIX, row - 1, column - 1, &index))
            return FC_BAD_ADDRESS;
        return register_arithmetic(state, command, slot(state, index), true);
    }
    bool index_register = !indirect && operand == FC_OPERAND_I;
    if (!index_register && operand >= state->registers)
        return FC_BAD_ADDRESS;
    uint8_t *address = index_register ? state->index_register : slot(state, operand);
    if (command == FC_DSE || command == FC_ISG)
        return update_counter(state, command, address);
    if (arithmetic)
        return register_arithmetic(state, command, address, false);
    if (command == FC_STORE) {
        pack_value(address, calc->stack[0]);
        calc->lift = 1;
    } else {
        recall_value(calc, unpack_value(address));
    }
    return FC_OK;
}

#ifdef FEASIBILITY_DECIMAL34
#include "runtime_wide.inc"
#endif

unsigned fc_execute(FeasibleCalculator *state, unsigned command, unsigned operand)
{
    Calculator *calc = state->calc;
    if (!supported(command))
        return FC_UNSUPPORTED;
    if (command < 10 || command == FC_POINT || command == EEX ||
        (calc->entering && (command == CHS || command == BACKSPACE)))
        return numeric_entry(state, command);
    switch (command) {
    case FC_PAUSE: case FC_STOP:
    case FC_RECALL: case LAST_X: case FC_CLEAR_REGISTERS:
    case FC_DEG: case FC_RAD: case FC_GRAD: case FC_FIX: case FC_SCI: case FC_ENG:
        finish_entry(calc);
        break;
    default:
        break;
    }
#ifndef FEASIBILITY_DECIMAL34
    if ((command == FC_PI || command == FC_RANDOM || command == FC_RANDOM_RECALL ||
         (command >= FC_SIGMA_RECALL && command <= FC_REGRESSION)) && calc->entering)
        calc->lift = 1;
    calc->entering = 0;
#endif
    switch (command) {
#ifndef FEASIBILITY_DECIMAL34
    case FC_PI:
        recall_value(calc, (Decimal){3141592654, -9});
        return FC_OK;
    case FC_CLEAR_REGISTERS:
        for (unsigned reg = 0; reg < state->registers; ++reg)
            write_value(state, reg, (Decimal){0, 0});
        pack_value(state->index_register, (Decimal){0, 0});
        return FC_OK;
    case FC_RANDOM: case FC_RANDOM_STORE: case FC_RANDOM_RECALL:
        return random_value(state, command);
    case FC_SIGMA_ADD: case FC_SIGMA_SUBTRACT: case FC_SIGMA_CLEAR: case FC_SIGMA_RECALL:
    case FC_MEAN: case FC_STDDEV: case FC_REGRESSION: case FC_ESTIMATE:
        return statistics(state, command);
    case ENTER:
        calculator_lift(calc);
        calc->retain_imaginary_entry = 0;
        calc->lift = 0;
        return FC_OK;
    case ENTER_IMAGINARY: case EXCHANGE_IMAGINARY:
        if (calc->stack[0].scale == MATRIX_DESCRIPTOR_SCALE ||
            (command == ENTER_IMAGINARY && calc->stack[1].scale == MATRIX_DESCRIPTOR_SCALE))
            return FC_MATRIX_TEST_ERROR;
        calculator_enter_imaginary(calc, command == EXCHANGE_IMAGINARY);
        return FC_OK;
    case VIEW_IMAGINARY:
        if (calc->complex_mode && state->run.status != FC_RUNNING)
            state->temporary_view = FC_VIEW_IMAGINARY;
        return FC_OK;
    case CHS:
        if (calc->stack[0].scale == MATRIX_DESCRIPTOR_SCALE)
            return FC_DOMAIN;
        calc->stack[0].mantissa = -calc->stack[0].mantissa;
        return FC_OK;
    case CLEAR_X: case BACKSPACE:
        calc->stack[0] = (Decimal){0, 0};
        calc->retain_imaginary_entry = calc->complex_mode;
        calc->lift = 0;
        return FC_OK;
    case LAST_X:
        if (calc->lift)
            calculator_lift(calc);
        calc->stack[0] = calc->last_x;
        if (calc->complex_mode)
            calc->imaginary[0] = calc->last_imaginary;
        calc->retain_imaginary_entry = 0;
        calc->lift = 1;
        return FC_OK;
    case FC_ROUND: {
        Decimal x = calc->stack[0];
        if (x.scale == MATRIX_DESCRIPTOR_SCALE)
            return FC_DOMAIN;
        int scale = state->format ? x.scale + 9 : 0;
        uint32_t overflow = 0;
        Decimal rounded = decimal_round(x, scale - calc->fix_digits, &overflow);
        if (!overflow)
            calc->stack[0] = rounded;
        calc->last_x = x;
        if (calc->complex_mode)
            calc->last_imaginary = calc->imaginary[0];
        calc->lift = 1;
        calc->retain_imaginary_entry = 0;
        return FC_OK;
    }
    case FC_ROLL_DOWN: case FC_ROLL_UP: {
        unsigned step = command == FC_ROLL_DOWN ? 1 : 3;
        rotate_stack(calc->stack, step);
        if (calc->complex_mode)
            rotate_stack(calc->imaginary, step);
        calc->retain_imaginary_entry = 0;
        calc->lift = 1;
        return FC_OK;
    }
    case EXCHANGE: {
        Decimal saved = calc->stack[0];
        calc->stack[0] = calc->stack[1];
        calc->stack[1] = saved;
        if (calc->complex_mode) {
            saved = calc->imaginary[0];
            calc->imaginary[0] = calc->imaginary[1];
            calc->imaginary[1] = saved;
        }
        calc->retain_imaginary_entry = 0;
        calc->lift = 1;
        return FC_OK;
    }
    case FC_STORE: case FC_RECALL: case FC_DSE: case FC_ISG:
    case FC_EXCHANGE_REGISTER:
    case FC_STORE_ADD: case FC_STORE_SUBTRACT: case FC_STORE_MULTIPLY: case FC_STORE_DIVIDE:
    case FC_RECALL_ADD: case FC_RECALL_SUBTRACT: case FC_RECALL_MULTIPLY: case FC_RECALL_DIVIDE:
        return register_command(state, command, operand);
#endif
    case FC_DEG: case FC_RAD: case FC_GRAD:
        calc->angle_mode = command - FC_DEG;
        return FC_OK;
    case FC_FIX: case FC_SCI: case FC_ENG:
        if (operand == FC_OPERAND_I)
            operand = index_magnitude(unpack_value(state->index_register));
        if (operand > 9)
            return FC_DOMAIN;
        state->format = command - FC_FIX;
        calc->fix_digits = operand;
        return FC_OK;
    case FC_LABEL:
        calc->entering = 0;
        calc->lift = 1;
        return FC_OK;
    case FC_CALL: case FC_GOTO: {
        calc->entering = 0;
        unsigned destination;
        if (operand == FC_OPERAND_I) {
            Decimal index = unpack_value(state->index_register);
            unsigned value = index_magnitude(index);
            if (index.mantissa < 0) {
                if (!line_offset(state, value ? value - 1 : 0, &destination))
                    return FC_LABEL_MISSING;
            } else if (value >= 25 || !search_label(state, index_label(value), &destination)) {
                return FC_LABEL_MISSING;
            }
        } else if (!search_label(state, operand, &destination)) {
            return FC_LABEL_MISSING;
        }
        if (command == FC_CALL) {
            if (state->run.status == FC_RUNNING) {
                if (state->run.depth == FC_RETURN_DEPTH)
                    return FC_RETURN_DEPTH_ERROR;
                state->run.returns[state->run.depth++] = state->run.pc;
            } else {
                state->run.depth = 0;
                state->run.status = FC_RUNNING;
            }
            calc->lift = 1;
        }
        state->run.pc = destination;
        return FC_OK;
    }
    case FC_RETURN:
        calc->entering = 0;
        calc->lift = 1;
        if (state->run.depth) {
            state->run.pc = state->run.returns[--state->run.depth];
        } else {
            state->run.pc = 0;
            state->run.status = FC_IDLE;
        }
        return FC_OK;
    case FC_STOP:
        state->run.status = FC_IDLE;
        return FC_OK;
    case FC_PAUSE:
        if (state->run.status == FC_RUNNING && !state->numerical)
            state->run.status = FC_TIMED_PAUSE;
        return FC_OK;
    case FC_TEST_ZERO: case FC_TEST_LE: case FC_TEST:
#ifdef FEASIBILITY_DECIMAL34
        calc->entering = 0;
#endif
        return conditional_test(state, command, operand);
#ifndef FEASIBILITY_DECIMAL34
    case FC_STORE_RESULT:
        if (!is_matrix_descriptor(calc->stack[0]))
            return FC_MATRIX_ARGUMENT;
        state->result_matrix = calc->stack[0].mantissa;
        return FC_OK;
    case FC_RECALL_RESULT:
        operand = state->result_matrix;
        /* Fall through to the matrix command handler. */
        __attribute__((fallthrough));
    case FC_DIM: case FC_MATRIX_STORE: case FC_MATRIX_RECALL:
    case FC_MATRIX_DESCRIPTOR: case FC_MATRIX_DIMENSIONS: case FC_RESULT: case FC_MATRIX_OP:
    case FC_MATRIX_STORE_STACK: case FC_MATRIX_RECALL_STACK: case FC_MATRIX_FILL:
        if (operand == FC_OPERAND_INDIRECT && command == FC_DIM) {
            Decimal requested = calc->stack[0];
            unsigned highest = index_magnitude(requested);
            if (requested.scale == MATRIX_DESCRIPTOR_SCALE)
                return FC_DOMAIN;
            if (highest < 1)
                highest = 1;
            return resize(state, highest + 1, 5, 0, 0);
        }
        if (operand == FC_OPERAND_INDIRECT && command == FC_MATRIX_DIMENSIONS) {
            recall_value(calc, dimension_number(state->registers - 1));
            return FC_OK;
        }
        if (operand == FC_OPERAND_I || operand == FC_OPERAND_INDIRECT) {
            Decimal index = unpack_value(state->index_register);
            if (!is_matrix_descriptor(index))
                return command == FC_DIM || command == FC_MATRIX_DIMENSIONS
                       ? FC_MATRIX_ARGUMENT : FC_BAD_ADDRESS;
            operand = index.mantissa;
        }
        return matrix_command(state, command, operand);
#endif
    case FC_SET_FLAG: case FC_CLEAR_FLAG: case FC_TEST_FLAG: {
#ifdef FEASIBILITY_DECIMAL34
        calc->entering = 0;
#endif
        if (operand == FC_OPERAND_I)
            operand = index_magnitude(unpack_value(state->index_register));
        if (operand > 9)
            return FC_BAD_FLAG;
        unsigned mask = 1u << operand;
        bool set = operand == 8 ? calc->complex_mode : (state->user_flags & mask) != 0;
        if (operand == 8 && command != FC_TEST_FLAG) {
#ifdef FEASIBILITY_DECIMAL34
            wide_set_complex(state, command == FC_SET_FLAG);
#else
            calculator_set_complex_mode(calc, command == FC_SET_FLAG);
#endif
        } else if (command == FC_SET_FLAG)
            state->user_flags |= mask;
        else if (command == FC_CLEAR_FLAG)
            state->user_flags &= ~mask;
        else if (!set && state->run.status == FC_RUNNING) {
            unsigned ignored_command, ignored_operand;
            state->run.pc += fc_instruction(state, state->run.pc, &ignored_command, &ignored_operand);
        }
        if (command != FC_TEST_FLAG)
            calc->lift = 1;
        return FC_OK;
    }
    case FC_SOLVE: case FC_INTEGRATE:
#ifdef FEASIBILITY_DECIMAL34
    {
        unsigned result = wide_numerical_command(state, command, operand);
        calc->entering = 0;
        return result;
    }
    default: {
        if (wide_callback_workspace(state, command))
            return FC_STORAGE;
        unsigned result = wide_execute(state, command, operand);
        if (result != FC_WIDE_UNAVAILABLE)
            calc->entering = 0;
        const FcStoredValue *x = &state->snapshot.stack[0];
        calc->stack[0] = wide_descriptor(x)
                        ? (Decimal){x->bytes[0], MATRIX_DESCRIPTOR_SCALE} : (Decimal){0, 0};
        return result;
    }
#else
        return numerical_command(state, command, operand);
    default:
        if (calc->stack[0].scale == MATRIX_DESCRIPTOR_SCALE ||
            calc->stack[1].scale == MATRIX_DESCRIPTOR_SCALE) {
            if (command == PLUS || command == MINUS || command == MULTIPLY)
                return matrix_arithmetic(state, command);
            if (command == RECIPROCAL && calc->stack[0].scale == MATRIX_DESCRIPTOR_SCALE)
                return matrix_inverse(state);
            if (command == DIVIDE)
                return matrix_divide(state);
            if (command == POWER || command == PERCENT ||
                command == DELTA_PERCENT || command == COMBINATION || command == PERMUTATION ||
                calc->stack[0].scale == MATRIX_DESCRIPTOR_SCALE)
                return FC_MATRIX_TEST_ERROR;
        }
        if (calc->stack[0].scale < -108 || calc->stack[0].scale > 90)
            return FC_DOMAIN;
        if (!calc->complex_mode && (command == TO_RECTANGULAR || command == TO_POLAR) &&
            (calc->stack[1].scale < -108 || calc->stack[1].scale > 90))
            return FC_DOMAIN;
        calc->error = 0;
        calculator_math(calc, command);
        calc->retain_imaginary_entry = 0;
        calc->lift = 1;
        return complete_arithmetic(state, calc->error);
#endif
    }
}

unsigned fc_step(FeasibleCalculator *state)
{
    if (state->run.status != FC_RUNNING)
        return FC_OK;
    if (state->run.pc == state->program_length)
        return fc_execute(state, FC_RETURN, 0);
    unsigned command, operand;
    unsigned width = fc_instruction(state, state->run.pc, &command, &operand);
    if (width)
        state->run.pc += width;
    state->error = width ? fc_execute(state, command, operand) : FC_PROGRAM;
    if (state->error)
        state->run.status = FC_IDLE;
    return state->error;
}

unsigned fc_view_release(FeasibleCalculator *state, unsigned contact)
{
    if ((contact == CONTACT_COS && state->temporary_view == FC_VIEW_IMAGINARY) ||
        (contact == CONTACT_RCL && state->temporary_view == FC_VIEW_MEMORY) ||
        (contact == CONTACT_BACKSPACE && state->temporary_view == FC_VIEW_MANTISSA))
        return state->temporary_view;
    return FC_VIEW_NONE;
}

_Static_assert(sizeof(FeasibleCalculator) <= FC_RETAINED_BYTES - 8, "mode layout too large");
unsigned FC_ENGINE(line_digits)(void *raw, bool increment)
{
    FeasibleCalculator *state = raw;
    if (increment)
        return ++state->line_digits;
    state->line_digits = 0;
    return 0;
}
bool FC_ENGINE(board_boot)(void *state, Calculator *working)
{
    return fc_boot(state, working);
}
void FC_ENGINE(board_checkpoint)(void *state)
{
    fc_checkpoint(state);
}
unsigned FC_ENGINE(board_execute)(void *state, unsigned command, unsigned operand)
{
    return fc_execute(state, command, operand);
}
unsigned FC_ENGINE(board_edit)(void *state, unsigned command, unsigned operand)
{
    return fc_edit(state, command, operand);
}
unsigned FC_ENGINE(board_delete)(void *state)
{
    return fc_delete(state);
}
unsigned FC_ENGINE(board_step)(void *state)
{
    return fc_step(state);
}
bool FC_ENGINE(board_should_blink)(const void *state)
{
    return fc_should_blink(state);
}
unsigned FC_ENGINE(board_view_release)(void *state, unsigned key)
{
    return fc_view_release(state, key);
}
unsigned FC_ENGINE(board_instruction)(const void *state, unsigned offset, unsigned *command, unsigned *operand)
{
    return fc_instruction(state, offset, command, operand);
}
