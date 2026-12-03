/* Wide values stay encoded in the retained stack and arena. The working
 * Calculator supplies the editor, entry flags and display controls. */
static void wide_set_complex(FeasibleCalculator *state, bool enabled)
{
    if (state->calc->complex_mode != enabled) {
        for (unsigned i = 0; i < 4; ++i)
            state->snapshot.imaginary[i] = (FcStoredValue){0};
        state->snapshot.last_imaginary = (FcStoredValue){0};
        calculator_set_complex_mode(state->calc, enabled);
        state->calc->retain_imaginary_entry = 0;
    }
}

static void wide_lift(FeasibleCalculator *state)
{
    for (unsigned i = 3; i > 0; --i) {
        state->snapshot.stack[i] = state->snapshot.stack[i - 1];
        if (state->calc->complex_mode)
            state->snapshot.imaginary[i] = state->snapshot.imaginary[i - 1];
    }
}

static void wide_drop(FeasibleCalculator *state)
{
    for (unsigned i = 1; i < 3; ++i) {
        state->snapshot.stack[i] = state->snapshot.stack[i + 1];
        if (state->calc->complex_mode)
            state->snapshot.imaginary[i] = state->snapshot.imaginary[i + 1];
    }
}

static void wide_save_last(FeasibleCalculator *state)
{
    state->snapshot.last_x = state->snapshot.stack[0];
    if (state->calc->complex_mode)
        state->snapshot.last_imaginary = state->snapshot.imaginary[0];
}

static void wide_recall(FeasibleCalculator *state, FcStoredValue value)
{
    if (state->calc->lift)
        wide_lift(state);
    state->snapshot.stack[0] = value;
    if (state->calc->complex_mode &&
        (state->calc->lift || !state->calc->retain_imaginary_entry || wide_descriptor(&value)))
        state->snapshot.imaginary[0] = (FcStoredValue){0};
    state->calc->retain_imaginary_entry = 0;
    state->calc->lift = 1;
}

static FcStoredValue wide_from_integer(unsigned value)
{
    FcStoredValue stored;
    pack_value((uint8_t *)&stored, dimension_number(value));
    return stored;
}

static unsigned wide_index_value(const Decimal34 *value)
{
    if (!value->digit[0] || value->exponent < 0)
        return 0;
    if (value->exponent > 3)
        return 10000;
    unsigned index = 0;
    for (int i = 0; i <= value->exponent; ++i)
        index = 10 * index + value->digit[i];
    return index;
}

static unsigned wide_index(const FcStoredValue *stored)
{
    if (wide_descriptor(stored))
        return 10000;
    Decimal34 value;
    d34_unpack(&value, stored);
    return wide_index_value(&value);
}

static void wide_number_part(Decimal34 *value, bool fractional)
{
    int whole = value->exponent + 1;
    if (whole <= 0 || whole >= D34_DIGITS) {
        if (fractional == (whole >= D34_DIGITS))
            *value = (Decimal34){0};
        return;
    }
    if (!fractional) {
        for (unsigned i = whole; i < D34_DIGITS; ++i)
            value->digit[i] = 0;
        return;
    }

    unsigned first = whole;
    while (first < D34_DIGITS && !value->digit[first])
        ++first;
    if (first == D34_DIGITS) {
        *value = (Decimal34){0};
        return;
    }
    value->exponent -= first;
    for (unsigned i = 0; i < D34_DIGITS; ++i)
        value->digit[i] = i + first < D34_DIGITS ? value->digit[i + first] : 0;
}

static unsigned wide_angle_units(unsigned mode)
{
    return mode == DEG ? 90 : mode == GRAD ? 100 : 0;
}

static void wide_round(Decimal34 *value, int keep)
{
    if (keep >= D34_DIGITS || !value->digit[0])
        return;
    if (keep < 0 || (!keep && value->digit[0] < 5)) {
        *value = (Decimal34){0};
        return;
    }

    bool carry = value->digit[keep] >= 5;
    for (unsigned i = keep; i < D34_DIGITS; ++i)
        value->digit[i] = 0;
    while (carry && keep && value->digit[keep - 1] == 9)
        value->digit[--keep] = 0;
    if (!carry)
        return;
    if (keep) {
        ++value->digit[keep - 1];
    } else {
        value->digit[0] = 1;
        ++value->exponent;
    }
}

static unsigned wide_coordinates(FeasibleCalculator *state, bool rectangular)
{
    FcStoredValue *stack = state->snapshot.stack;
    FcStoredValue *ordinate = state->calc->complex_mode ? state->snapshot.imaginary : &stack[1];
    if (wide_descriptor(stack) || wide_descriptor(ordinate))
        return FC_MATRIX_TEST_ERROR;
    Decimal34 x, y;
    d34_unpack(&x, stack);
    d34_unpack(&y, ordinate);
    unsigned status = d34_coordinates(&x, &y, &x, &y,
                                      wide_angle_units(state->calc->angle_mode), rectangular);
    wide_save_last(state);
    d34_pack(stack, &x, 0);
    d34_pack(ordinate, &y, 0);
    state->calc->retain_imaginary_entry = 0;
    state->calc->lift = 1;
    return complete_arithmetic(state, status);
}

__attribute__((noinline))
static unsigned wide_basic_arithmetic(FeasibleCalculator *state, unsigned command,
                                      FcStoredValue *out, const FcStoredValue *a,
                                      const FcStoredValue *b)
{
    Decimal34 left, right, result;
    d34_unpack(&left, a);
    d34_unpack(&right, b);
    unsigned status;
    switch (command) {
    case MINUS:
        if (right.digit[0])
            right.negative ^= 1;
        /* Fall through. */
        __attribute__((fallthrough));
    case PLUS:
        status = d34_add(&result, &left, &right, D34_EXTENDED);
        break;
    case PERCENT:
        right.exponent -= 2;
        /* Fall through. */
        __attribute__((fallthrough));
    case MULTIPLY:
        status = d34_multiply(&result, &left, &right, D34_EXTENDED);
        break;
    default:
        status = d34_divide(&result, &left, &right, D34_EXTENDED);
        break;
    }
    if (status == D34_DOMAIN)
        return FC_DIVIDE_ZERO;
    d34_pack(out, &result, 0);
    return complete_arithmetic(state, status);
}

static unsigned wide_advanced_arithmetic(FeasibleCalculator *state, unsigned command,
                                         FcStoredValue *out, const FcStoredValue *a,
                                         const FcStoredValue *b)
{
    Decimal34 left, right, result;
    d34_unpack(&left, a);
    d34_unpack(&right, b);
    unsigned status;
    switch (command) {
    case DELTA_PERCENT:
        status = d34_delta_percent(&result, &left, &right);
        break;
    case SIN: case COS: case TAN: case ASIN: case ACOS: case ATAN: {
        unsigned units = wide_angle_units(state->calc->angle_mode);
        if (command <= TAN)
            status = d34_circular(&result, &left, command - SIN, units);
        else
            status = d34_inverse_circular(&result, &left, command - ASIN, units);
        break;
    }
    case SINH: case COSH: case TANH:
        status = d34_hyperbolic(&result, &left, command - SINH);
        break;
    case ASINH: case ACOSH: case ATANH:
        status = d34_inverse_hyperbolic(&result, &left, command - ASINH);
        break;
    case TO_HMS: case TO_HOURS:
        status = d34_convert_hours(&result, &left, command == TO_HMS);
        break;
    case TO_RADIANS: case TO_DEGREES:
        status = d34_convert_angle(&result, &left, command == TO_RADIANS);
        break;
    case COMBINATION: case PERMUTATION:
        status = d34_counting(&result, &left, &right, command == COMBINATION);
        break;
    case POWER:
        status = d34_power(&result, &left, &right);
        break;
    case E_TO_X:
        status = d34_exp(&result, &left);
        break;
    case TEN_TO_X:
        status = d34_exp10(&result, &left);
        break;
    case LN:
        status = d34_ln(&result, &left);
        break;
    case LOG:
        status = d34_log10(&result, &left);
        break;
    default:
        status = d34_sqrt(&result, &left, D34_EXTENDED);
        break;
    }
    if (status == D34_DOMAIN)
        return FC_DOMAIN;
    d34_pack(out, &result, 0);
    return complete_arithmetic(state, status);
}

/* Gamma already has a deep call chain. Avoid keeping the generic
 * advanced arithmetic frame live while it runs in an integrand. */
__attribute__((noinline))
static unsigned wide_factorial(FeasibleCalculator *state, FcStoredValue *out, const FcStoredValue *in)
{
    Decimal34 input, result;
    d34_unpack(&input, in);
    unsigned status = d34_factorial(&result, &input);
    d34_pack(out, &result, 0);
    return complete_arithmetic(state, status);
}

static unsigned wide_arithmetic(FeasibleCalculator *state, unsigned command,
                                FcStoredValue *out, const FcStoredValue *a,
                                const FcStoredValue *b)
{
    if (wide_descriptor(a) || wide_descriptor(b))
        return FC_MATRIX_TEST_ERROR;
    switch (command) {
    case PLUS: case MINUS: case MULTIPLY: case DIVIDE: case PERCENT:
        return wide_basic_arithmetic(state, command, out, a, b);
    case FACTORIAL:
        return wide_factorial(state, out, a);
    default:
        return wide_advanced_arithmetic(state, command, out, a, b);
    }
}

static unsigned wide_update_counter(FeasibleCalculator *state, unsigned command,
                                    FcStoredValue *address)
{
    if (wide_descriptor(address))
        return FC_MATRIX_TEST_ERROR;
    Decimal34 whole;
    d34_unpack(&whole, address);
    Decimal34 fraction = whole;
    wide_number_part(&whole, false);
    wide_number_part(&fraction, true);

    /* Decode the three limit digits and two increment digits. */
    unsigned fields = 0;
    for (int place = 1; place <= 5; ++place) {
        int index = fraction.exponent + place;
        fields *= 10;
        if (index >= 0 && index < D34_DIGITS)
            fields += fraction.digit[index];
    }
    unsigned step = fields % 100;
    if (!step)
        step = 1;
    const FcStoredValue packed_step = wide_from_integer(step);
    Decimal34 increment, updated;
    d34_unpack(&increment, &packed_step);
    increment.negative = command == FC_DSE;
    unsigned status = d34_add(&updated, &whole, &increment, D34_EXTENDED);

    bool above = !updated.negative && wide_index_value(&updated) > fields / 100;
    fraction.negative = updated.negative;
    status |= d34_add(&updated, &updated, &fraction, D34_EXTENDED);
    d34_pack(address, &updated, 0);
    if (above == (command == FC_ISG))
        skip_next(state);
    return complete_arithmetic(state, status);
}

static unsigned wide_matrix(FeasibleCalculator *state, unsigned command, unsigned matrix);

static unsigned wide_accumulate(FeasibleCalculator *state, unsigned command,
                                Decimal34 sums[STAT_COUNT])
{
    FcStoredValue *stack = state->snapshot.stack;
    if (wide_descriptor(&stack[0]) || wide_descriptor(&stack[1]))
        return FC_MATRIX_TEST_ERROR;
    Decimal34 x, y;
    d34_unpack(&x, &stack[0]);
    d34_unpack(&y, &stack[1]);
    const Decimal34 one = {.digit = {1}};
    const Decimal34 *const a[] = {&one, &x, &x, &y, &y, &x};
    const Decimal34 *const b[] = {&one, &one, &x, &one, &y, &y};
    unsigned status = 0;
    for (unsigned i = 0; i < STAT_COUNT; ++i) {
        Decimal34 left[] = {sums[i], *a[i]}, right[] = {one, *b[i]};
        if (command == FC_SIGMA_SUBTRACT && right[1].digit[0])
            right[1].negative ^= 1;
        status |= d34_dot(&sums[i], left, right, 2, D34_EXTENDED);
        d34_pack((FcStoredValue *)slot(state, STAT_BASE + i), &sums[i], 0);
    }
    wide_save_last(state);
    d34_pack(&stack[0], &sums[STAT_N], 0);
    state->calc->lift = 0;
    state->calc->retain_imaginary_entry = 0;
    return complete_arithmetic(state, status);
}

static void wide_statistics_pair(FeasibleCalculator *state, FcStoredValue x,
                                 FcStoredValue y, bool estimate)
{
    if (estimate) {
        wide_save_last(state);
        state->snapshot.last_imaginary = (FcStoredValue){0};
    } else if (state->calc->lift || state->calc->entering)
        wide_lift(state);
    wide_lift(state);
    state->snapshot.stack[0] = x;
    state->snapshot.stack[1] = y;
    state->snapshot.imaginary[0] = state->snapshot.imaginary[1] = (FcStoredValue){0};
    state->calc->retain_imaginary_entry = 0;
    state->calc->lift = 1;
}

__attribute__((noinline))
static unsigned wide_statistics(FeasibleCalculator *state, unsigned command)
{
    if (state->registers < STAT_BASE + STAT_COUNT)
        return FC_STORAGE;
    FcStoredValue *stack = state->snapshot.stack;
    if (command == FC_SIGMA_CLEAR) {
        for (unsigned i = 0; i < STAT_COUNT; ++i)
            *(FcStoredValue *)slot(state, STAT_BASE + i) = (FcStoredValue){0};
        for (unsigned i = 0; i < 4; ++i)
            stack[i] = (FcStoredValue){0};
        return FC_OK;
    }
    if (command == FC_SIGMA_RECALL) {
        wide_statistics_pair(state, *(FcStoredValue *)slot(state, STAT_BASE + STAT_X),
                              *(FcStoredValue *)slot(state, STAT_BASE + STAT_Y), false);
        return FC_OK;
    }

    Decimal34 sums[STAT_COUNT];
    for (unsigned i = 0; i < STAT_COUNT; ++i) {
        const FcStoredValue *cell = (const FcStoredValue *)slot(state, STAT_BASE + i);
        if (wide_descriptor(cell))
            return FC_MATRIX_TEST_ERROR;
        d34_unpack(&sums[i], cell);
    }
    if (command == FC_SIGMA_ADD || command == FC_SIGMA_SUBTRACT)
        return wide_accumulate(state, command, sums);
    bool estimate = command == FC_ESTIMATE;
    Decimal34 x, y, sample = {0};
    if (estimate) {
        if (wide_descriptor(stack))
            return FC_STATISTICS_ERROR;
        d34_unpack(&sample, stack);
    }
    unsigned status = d34_statistics(&x, &y, sums, &sample, command - FC_MEAN);
    if (status == D34_DOMAIN)
        return FC_STATISTICS_ERROR;
    FcStoredValue first, second;
    d34_pack(&first, &x, 0);
    d34_pack(&second, &y, 0);
    wide_statistics_pair(state, first, second, estimate);
    return complete_arithmetic(state, status);
}

static unsigned wide_register(FeasibleCalculator *state, unsigned command, unsigned operand)
{
    FcStoredValue *stack = state->snapshot.stack;
    FcStoredValue *index = (FcStoredValue *)state->index_register;
    FcStoredValue *address;
    bool counter = command == FC_DSE || command == FC_ISG;
    bool arithmetic = command >= FC_STORE_ADD && command <= FC_RECALL_DIVIDE;
    bool matrix_cell = false;
    if (operand == FC_OPERAND_I) {
        address = index;
    } else {
        if (operand == FC_OPERAND_INDIRECT) {
            if (wide_descriptor(index)) {
                if (command == FC_STORE || command == FC_RECALL)
                    return wide_matrix(state, command == FC_STORE ? FC_MATRIX_STORE : FC_MATRIX_RECALL,
                                       index->bytes[0] | (state->user_mode ? FC_MATRIX_USER : 0));
                if (counter)
                    return FC_BAD_ADDRESS;
                operand = FC_REGISTER_MATRIX + index->bytes[0];
                matrix_cell = true;
            } else {
                operand = wide_index(index);
            }
        } else {
            matrix_cell = command >= FC_EXCHANGE_REGISTER &&
                          operand >= FC_REGISTER_MATRIX && operand < FC_REGISTER_MATRIX + 5;
        }
        if (matrix_cell) {
            unsigned row = wide_index((const FcStoredValue *)slot(state, 0));
            unsigned column = wide_index((const FcStoredValue *)slot(state, 1));
            unsigned cell;
            if (!row || !column ||
                !matrix_index(state, operand - FC_REGISTER_MATRIX, row - 1, column - 1, &cell))
                return FC_BAD_ADDRESS;
            address = (FcStoredValue *)slot(state, cell);
        } else {
            if (operand >= state->registers)
                return FC_BAD_ADDRESS;
            address = (FcStoredValue *)slot(state, operand);
        }
    }
    if (counter)
        return wide_update_counter(state, command, address);
    if (arithmetic) {
        static const uint8_t operators[] = {PLUS, MINUS, MULTIPLY, DIVIDE};
        bool store = command <= FC_STORE_DIVIDE;
        unsigned operation = operators[command - (store ? FC_STORE_ADD : FC_RECALL_ADD)];
        unsigned status = wide_arithmetic(state, operation, store ? address : stack,
                                          store ? address : stack, store ? stack : address);
        if (!status)
            state->calc->lift = 1;
        return status;
    }
    if (command == FC_RECALL) {
        wide_recall(state, *address);
    } else if (command == FC_STORE) {
        *address = *stack;
        state->calc->lift = 1;
    } else {
        if (matrix_cell && wide_descriptor(stack))
            return FC_DOMAIN;
        FcStoredValue saved = *stack;
        *stack = *address;
        *address = saved;
        state->calc->lift = 1;
    }
    return FC_OK;
}

static void wide_update_matrix_index(FcStoredValue *cell, unsigned index)
{
    Decimal34 previous, whole;
    d34_unpack(&previous, cell);
    bool negative = previous.negative;
    wide_number_part(&previous, true);
    FcStoredValue packed = wide_from_integer(index);
    if (index == 1 && !previous.digit[0]) {
        *cell = packed;
        return;
    }
    d34_unpack(&whole, &packed);
    whole.negative = negative;
    d34_add(&whole, &whole, &previous, D34_EXTENDED);
    d34_pack(cell, &whole, 0);
}

static unsigned wide_matrix(FeasibleCalculator *state, unsigned command, unsigned matrix)
{
    FcStoredValue *stack = state->snapshot.stack;
    FcStoredValue *index = (FcStoredValue *)state->index_register;
    bool element = command == FC_MATRIX_STORE || command == FC_MATRIX_RECALL;
    bool stack_index = command == FC_MATRIX_STORE_STACK || command == FC_MATRIX_RECALL_STACK;
    bool advance = element && (matrix & FC_MATRIX_USER);
    if (element)
        matrix &= ~FC_MATRIX_USER;
    if (matrix == FC_OPERAND_I || matrix == FC_OPERAND_INDIRECT) {
        if (!wide_descriptor(index))
            return FC_MATRIX_ARGUMENT;
        matrix = index->bytes[0];
    }
    if (matrix >= 5)
        return FC_MATRIX_ARGUMENT;
    ArenaMatrix shape = state->matrices[matrix];
    if (command == FC_DIM) {
        unsigned columns = wide_index(&stack[0]);
        unsigned rows = columns ? wide_index(&stack[1]) : 0;
        return resize(state, state->registers, matrix, rows, rows ? columns : 0);
    }
    if (command == FC_RESULT) {
        state->result_matrix = matrix;
    } else if (command == FC_MATRIX_DESCRIPTOR || command == FC_RECALL_RESULT) {
        FcStoredValue descriptor;
        pack_value((uint8_t *)&descriptor, (Decimal){matrix, MATRIX_DESCRIPTOR_SCALE});
        wide_recall(state, descriptor);
    } else if (command == FC_MATRIX_DIMENSIONS) {
        wide_recall(state, wide_from_integer(shape.rows));
        wide_recall(state, wide_from_integer(shape.columns));
    } else if (command == FC_MATRIX_FILL) {
        if (wide_descriptor(stack))
            return FC_MATRIX_TEST_ERROR;
        unsigned start = matrix_base(state, matrix);
        for (unsigned i = 0; i < cells(shape); ++i)
            *(FcStoredValue *)slot(state, start + i) = *stack;
    } else if (element || stack_index) {
        unsigned row = wide_index(stack_index ? &stack[1] : (FcStoredValue *)slot(state, 0));
        unsigned column = wide_index(stack_index ? &stack[0] : (FcStoredValue *)slot(state, 1));
        unsigned cell;
        if (!row || !column || !matrix_index(state, matrix, row - 1, column - 1, &cell))
            return FC_BAD_ADDRESS;
        FcStoredValue *address = (FcStoredValue *)slot(state, cell);
        if (command == FC_MATRIX_STORE || command == FC_MATRIX_STORE_STACK) {
            FcStoredValue value = stack[stack_index ? 2 : 0];
            if (wide_descriptor(&value))
                return FC_MATRIX_TEST_ERROR;
            *address = value;
            if (stack_index) {
                stack[0] = value;
                stack[1] = stack[2] = stack[3];
                if (state->calc->complex_mode) {
                    FcStoredValue *imaginary = state->snapshot.imaginary;
                    imaginary[0] = imaginary[2];
                    imaginary[1] = imaginary[2] = imaginary[3];
                }
            }
        } else if (stack_index) {
            stack[0] = *address;
            state->snapshot.imaginary[0] = (FcStoredValue){0};
            wide_drop(state);
        } else {
            wide_recall(state, *address);
        }
        if (advance) {
            if (++column > shape.columns) {
                column = 1;
                if (++row > shape.rows) {
                    row = 1;
                    skip_next(state);
                }
                wide_update_matrix_index((FcStoredValue *)slot(state, 0), row);
            }
            wide_update_matrix_index((FcStoredValue *)slot(state, 1), column);
        }
    } else {
        return FC_WIDE_UNAVAILABLE;
    }
    if (stack_index)
        state->calc->retain_imaginary_entry = 0;
    state->calc->lift = 1;
    return FC_OK;
}

typedef struct {
    FeasibleCalculator *state;
    unsigned left, right, left_stride, right_stride, terms, residual;
    bool subtract;
} WideMatrixPair;

static void wide_matrix_pair(const void *context, unsigned index, Decimal34 *a, Decimal34 *b)
{
    const WideMatrixPair *pair = context;
    if (index == pair->terms) {
        d34_unpack(a, (FcStoredValue *)slot(pair->state, pair->residual));
        *b = (Decimal34){.digit = {1}};
        return;
    }
    d34_unpack(a, (FcStoredValue *)slot(pair->state, pair->left + index * pair->left_stride));
    d34_unpack(b, (FcStoredValue *)slot(pair->state, pair->right + index * pair->right_stride));
    if (pair->subtract && b->digit[0])
        b->negative ^= 1;
}

static unsigned wide_matrix_product(FeasibleCalculator *state, bool transpose, bool residual)
{
    FcStoredValue *stack = state->snapshot.stack;
    if (!wide_descriptor(&stack[0]) || !wide_descriptor(&stack[1]))
        return FC_MATRIX_ARGUMENT;
    unsigned left = stack[1].bytes[0], right = stack[0].bytes[0], dest = state->result_matrix;
    ArenaMatrix a = state->matrices[left], b = state->matrices[right];
    unsigned rows = transpose ? a.columns : a.rows;
    unsigned terms = transpose ? a.rows : a.columns;
    if (terms != b.rows || dest == left || dest == right)
        return FC_MATRIX_ARGUMENT;
    if (residual && (state->matrices[dest].rows != rows ||
                     state->matrices[dest].columns != b.columns))
        return FC_MATRIX_ARGUMENT;
    unsigned status = resize(state, state->registers, dest, rows, b.columns);
    if (status)
        return status;
    unsigned a_base = matrix_base(state, left), b_base = matrix_base(state, right);
    unsigned out = matrix_base(state, dest);
    unsigned overflow = 0;
    for (unsigned row = 0; row < rows; ++row) {
        FC_PROGRESS();
        for (unsigned column = 0; column < b.columns; ++column) {
            WideMatrixPair pair = {state, a_base + (transpose ? row : row * a.columns),
                                   b_base + column, transpose ? a.columns : 1, b.columns,
                                   terms, residual ? out : FC_ARENA_SLOTS, residual};
            Decimal34 result;
            overflow |= d34_dot_read(&result, wide_matrix_pair, &pair, terms + residual, D34_EXTENDED);
            d34_pack((FcStoredValue *)slot(state, out++), &result, 0);
        }
    }
    wide_save_last(state);
    pack_value((uint8_t *)&stack[0], (Decimal){dest, MATRIX_DESCRIPTOR_SCALE});
    state->snapshot.imaginary[0] = (FcStoredValue){0};
    wide_drop(state);
    state->calc->lift = 1;
    return complete_arithmetic(state, overflow);
}

static unsigned wide_matrix_arithmetic(FeasibleCalculator *state, unsigned command)
{
    FcStoredValue *stack = state->snapshot.stack;
    bool x_matrix = wide_descriptor(&stack[0]), y_matrix = wide_descriptor(&stack[1]);
    unsigned dest = state->result_matrix;
    unsigned x = x_matrix ? stack[0].bytes[0] : stack[1].bytes[0];
    unsigned y = y_matrix ? stack[1].bytes[0] : x;
    ArenaMatrix shape = state->matrices[x], other = state->matrices[y];
    if (shape.rows != other.rows || shape.columns != other.columns)
        return FC_MATRIX_ARGUMENT;
    unsigned status = resize(state, state->registers, dest, shape.rows, shape.columns);
    if (status)
        return status;
    unsigned x_base = matrix_base(state, x), y_base = matrix_base(state, y);
    unsigned out = matrix_base(state, dest);
    for (unsigned i = 0; i < cells(shape); ++i) {
        const FcStoredValue *left = y_matrix ? (const FcStoredValue *)slot(state, y_base + i) : &stack[1];
        const FcStoredValue *right = x_matrix ? (const FcStoredValue *)slot(state, x_base + i) : &stack[0];
        status = wide_arithmetic(state, command, (FcStoredValue *)slot(state, out + i), left, right);
        if (status)
            return status;
    }
    wide_save_last(state);
    pack_value((uint8_t *)&stack[0], (Decimal){dest, MATRIX_DESCRIPTOR_SCALE});
    state->snapshot.imaginary[0] = (FcStoredValue){0};
    wide_drop(state);
    state->calc->lift = 1;
    return FC_OK;
}

static void wide_swap_cells(FeasibleCalculator *state, unsigned a, unsigned b)
{
    FcStoredValue saved = *(const FcStoredValue *)slot(state, a);
    move_slot(state, a, b);
    *(FcStoredValue *)slot(state, b) = saved;
}

static bool wide_larger_magnitude(Decimal34 left, Decimal34 right)
{
    left.negative = right.negative = false;
    return d34_compare(&left, &right) > 0;
}

static unsigned wide_lu_cell(FeasibleCalculator *state, unsigned base, unsigned order,
                             unsigned row, unsigned column, unsigned terms, Decimal34 *value)
{
    unsigned cell = base + row * order + column;
    const WideMatrixPair pair = {state, base + row * order, base + column, 1, order, terms, cell, true};
    return d34_dot_read(value, wide_matrix_pair, &pair, terms + 1, D34_EXTENDED);
}

static unsigned wide_factor(FeasibleCalculator *state, unsigned base, unsigned order)
{
    unsigned status = 0;
    for (unsigned k = 0; k < order; ++k) {
        FC_PROGRESS();
        unsigned pivot = k;
        Decimal34 best = {0}, reference = {0};
        for (unsigned row = k; row < order; ++row) {
            unsigned cell = base + row * order + k;
            Decimal34 value, original;
            d34_unpack(&original, (const FcStoredValue *)slot(state, cell));
            status |= wide_lu_cell(state, base, order, row, k, k, &value);
            d34_pack((FcStoredValue *)slot(state, cell), &value, 0);
            if (row == k || wide_larger_magnitude(value, best)) {
                best = value;
                pivot = row;
                reference = original;
            }
        }
        if (pivot != k)
            for (unsigned col = 0; col < order; ++col)
                wide_swap_cells(state, base + k * order + col, base + pivot * order + col);
        if (!best.digit[0]) {
            if (!reference.digit[0])
                for (unsigned row = 0; row < k; ++row) {
                    Decimal34 upper;
                    d34_unpack(&upper, (const FcStoredValue *)slot(state, base + row * order + k));
                    if (wide_larger_magnitude(upper, reference))
                        reference = upper;
                }
            int exponent = reference.digit[0] ? reference.exponent - D34_DIGITS : -99;
            best = (Decimal34){.digit = {1}, .exponent = exponent < -99 ? -99 : exponent};
        }
        d34_pack((FcStoredValue *)slot(state, base + k * (order + 1)), &best, pivot + 1);
        for (unsigned col = k + 1; col < order; ++col) {
            Decimal34 upper;
            status |= wide_lu_cell(state, base, order, k, col, k, &upper);
            d34_pack((FcStoredValue *)slot(state, base + k * order + col), &upper, 0);
        }
        for (unsigned row = k + 1; row < order; ++row) {
            FcStoredValue *cell = (FcStoredValue *)slot(state, base + row * order + k);
            Decimal34 lower;
            d34_unpack(&lower, cell);
            status |= d34_divide(&lower, &lower, &best, D34_EXTENDED);
            d34_pack(cell, &lower, 0);
        }
    }
    return status;
}

static unsigned wide_substitute(FeasibleCalculator *state, unsigned lu, unsigned result,
                                unsigned order, unsigned columns, bool backward)
{
    unsigned status = 0;
    for (unsigned i = 0; i < order; ++i) {
        unsigned row = backward ? order - 1 - i : i;
        unsigned first = backward ? row + 1 : 0;
        unsigned terms = backward ? order - first : row;
        Decimal34 pivot;
        if (backward)
            d34_unpack(&pivot, (const FcStoredValue *)slot(state, lu + row * (order + 1)));
        for (unsigned col = 0; col < columns; ++col) {
            unsigned cell = result + row * columns + col;
            const WideMatrixPair pair = {state, lu + row * order + first,
                                         result + first * columns + col,
                                         1, columns, terms, cell, true};
            Decimal34 value;
            if (backward)
                status |= d34_dot_divide_read(&value, wide_matrix_pair, &pair, terms + 1, &pivot);
            else
                status |= d34_dot_read(&value, wide_matrix_pair, &pair, terms + 1, D34_EXTENDED);
            d34_pack((FcStoredValue *)slot(state, cell), &value, 0);
        }
    }
    return status;
}

static unsigned wide_matrix_divide(FeasibleCalculator *state)
{
    FcStoredValue *stack = state->snapshot.stack;
    if (!wide_descriptor(&stack[0]) || !wide_descriptor(&stack[1]))
        return FC_MATRIX_ARGUMENT;
    unsigned source = stack[0].bytes[0], rhs = stack[1].bytes[0], dest = state->result_matrix;
    ArenaMatrix coefficient = state->matrices[source], target = state->matrices[rhs];
    unsigned order = coefficient.rows, columns = target.columns;
    if (!order || order != coefficient.columns || order != target.rows || !columns || dest == source)
        return FC_MATRIX_ARGUMENT;
    bool factored = fc_matrix_is_factored(state, source);
    if (factored || order == 1) {
        unsigned base = matrix_base(state, source);
        for (unsigned row = 0; row < order; ++row) {
            unsigned cell = base + row * (order + 1);
            unsigned pivot = pivot_row(state, cell, row);
            Decimal34 diagonal;
            d34_unpack(&diagonal, (const FcStoredValue *)slot(state, cell));
            if (pivot < row || pivot >= order || !diagonal.digit[0])
                return FC_DOMAIN;
        }
    }

    unsigned status = copy_matrix_result(state, rhs, dest);
    if (status)
        return status;
    unsigned lu = matrix_base(state, source), result = matrix_base(state, dest);
    if (order > 1 && !factored)
        status = wide_factor(state, lu, order);
    for (unsigned row = 0; row < order; ++row) {
        unsigned pivot = pivot_row(state, lu + row * (order + 1), row);
        if (pivot != row)
            for (unsigned col = 0; col < columns; ++col)
                wide_swap_cells(state, result + row * columns + col, result + pivot * columns + col);
    }
    status |= wide_substitute(state, lu, result, order, columns, false);
    status |= wide_substitute(state, lu, result, order, columns, true);
    wide_save_last(state);
    pack_value((uint8_t *)&stack[0], (Decimal){dest, MATRIX_DESCRIPTOR_SCALE});
    state->snapshot.imaginary[0] = (FcStoredValue){0};
    wide_drop(state);
    state->calc->lift = 1;
    return complete_arithmetic(state, status);
}

/* U is inverted in descending column order so the unread coefficients
 * remain available. Only the current column of L is saved for X L = inv(U). */
static unsigned wide_invert_upper(FeasibleCalculator *state, unsigned base, unsigned order)
{
    unsigned status = 0;
    const Decimal34 one = {.digit = {1}};
    for (unsigned col = order; col--;) {
        FC_PROGRESS();
        FcStoredValue *diagonal = (FcStoredValue *)slot(state, base + col * (order + 1));
        Decimal34 pivot, value;
        d34_unpack(&pivot, diagonal);
        status |= d34_divide(&value, &one, &pivot, D34_EXTENDED);
        d34_pack(diagonal, &value, 0);
        for (unsigned row = col; row--;) {
            d34_unpack(&pivot, (const FcStoredValue *)slot(state, base + row * (order + 1)));
            const WideMatrixPair pair = {state, base + row * order + row + 1,
                                         base + (row + 1) * order + col,
                                         1, order, col - row, FC_ARENA_SLOTS, true};
            status |= d34_dot_divide_read(&value, wide_matrix_pair, &pair, col - row, &pivot);
            d34_pack((FcStoredValue *)slot(state, base + row * order + col), &value, 0);
        }
    }
    return status;
}

typedef struct {
    FeasibleCalculator *state;
    const FcStoredValue *lower;
    unsigned row_base, column, order, row;
} WideInversePair;

static void wide_inverse_pair(const void *context, unsigned i, Decimal34 *a, Decimal34 *b)
{
    const WideInversePair *pair = context;
    unsigned column = pair->column + i + 1;
    if (column == pair->order) {
        if (pair->row <= pair->column)
            d34_unpack(a, (const FcStoredValue *)slot(pair->state, pair->row_base + pair->column));
        else
            *a = (Decimal34){0};
        *b = (Decimal34){.digit = {1}};
    } else {
        d34_unpack(a, (const FcStoredValue *)slot(pair->state, pair->row_base + column));
        d34_unpack(b, &pair->lower[column]);
        if (b->digit[0])
            b->negative ^= 1;
    }
}

static unsigned wide_invert_lower(FeasibleCalculator *state, unsigned base, unsigned order)
{
    FcStoredValue lower[order];
    unsigned status = 0;
    for (unsigned col = order; col--;) {
        FC_PROGRESS();
        for (unsigned k = col + 1; k < order; ++k)
            lower[k] = *(const FcStoredValue *)slot(state, base + k * order + col);
        for (unsigned row = 0; row < order; ++row) {
            const WideInversePair pair = {state, lower, base + row * order, col, order, row};
            Decimal34 value;
            status |= d34_dot_read(&value, wide_inverse_pair, &pair, order - col, D34_EXTENDED);
            d34_pack((FcStoredValue *)slot(state, pair.row_base + col), &value, 0);
        }
    }
    return status;
}

static unsigned wide_matrix_inverse(FeasibleCalculator *state)
{
    FcStoredValue *stack = state->snapshot.stack;
    unsigned source = stack[0].bytes[0], dest = state->result_matrix;
    ArenaMatrix shape = state->matrices[source];
    unsigned order = shape.rows;
    if (!order || order != shape.columns)
        return FC_MATRIX_ARGUMENT;
    if (order == 1) {
        Decimal34 entry;
        d34_unpack(&entry, (const FcStoredValue *)slot(state, matrix_base(state, source)));
        if (!entry.digit[0])
            return FC_DOMAIN;
    }
    unsigned status = copy_matrix_result(state, source, dest);
    if (status)
        return status;

    unsigned base = matrix_base(state, dest);
    if (order > 1 && !fc_matrix_is_factored(state, dest))
        status = wide_factor(state, base, order);
    uint8_t pivots[order];
    for (unsigned row = 0; row < order; ++row) {
        unsigned diagonal = base + row * (order + 1);
        unsigned pivot = pivot_row(state, diagonal, row);
        Decimal34 entry;
        d34_unpack(&entry, (const FcStoredValue *)slot(state, diagonal));
        if (pivot < row || pivot >= order || !entry.digit[0])
            return FC_DOMAIN;
        pivots[row] = pivot;
    }
    status |= wide_invert_upper(state, base, order);
    status |= wide_invert_lower(state, base, order);
    for (unsigned col = order; col--;) {
        FC_PROGRESS();
        if (col != pivots[col])
            for (unsigned row = 0; row < order; ++row)
                wide_swap_cells(state, base + row * order + col, base + row * order + pivots[col]);
    }

    wide_save_last(state);
    pack_value((uint8_t *)stack, (Decimal){dest, MATRIX_DESCRIPTOR_SCALE});
    state->calc->lift = 1;
    return complete_arithmetic(state, status);
}

typedef struct {
    FeasibleCalculator *state;
    unsigned base, stride;
} WideDeterminant;

static void wide_determinant_entry(const void *context, unsigned row, Decimal34 *value)
{
    const WideDeterminant *matrix = context;
    unsigned slot_index = matrix->base + row * matrix->stride;
    d34_unpack(value, (const FcStoredValue *)slot(matrix->state, slot_index));
    if (pivot_row(matrix->state, slot_index, row) != row)
        value->negative ^= 1;
}

static unsigned wide_matrix_determinant(FeasibleCalculator *state)
{
    FcStoredValue *stack = state->snapshot.stack;
    if (!wide_descriptor(stack))
        return FC_MATRIX_ARGUMENT;
    unsigned source = stack->bytes[0], dest = state->result_matrix;
    ArenaMatrix shape = state->matrices[source];
    if (shape.rows != shape.columns)
        return FC_MATRIX_ARGUMENT;
    unsigned status = copy_matrix_result(state, source, dest);
    if (status)
        return status;

    const WideDeterminant matrix = {state, matrix_base(state, dest), shape.rows + 1};
    if (shape.rows > 1 && !fc_matrix_is_factored(state, dest))
        status = wide_factor(state, matrix.base, shape.rows);
    Decimal34 result;
    status |= d34_product_read(&result, wide_determinant_entry, &matrix, shape.rows);
    wide_save_last(state);
    d34_pack(stack, &result, 0);
    state->calc->lift = 1;
    return complete_arithmetic(state, status);
}

typedef struct {
    FeasibleCalculator *state;
    unsigned base;
    bool squares;
} WideNorm;

static void wide_norm_pair(const void *context, unsigned i, Decimal34 *a, Decimal34 *b)
{
    const WideNorm *norm = context;
    d34_unpack(a, (const FcStoredValue *)slot(norm->state, norm->base + i));
    a->negative = false;
    *b = norm->squares ? *a : (Decimal34){.digit = {1}};
}

static unsigned wide_matrix_norm(FeasibleCalculator *state, bool frobenius)
{
    FcStoredValue *stack = state->snapshot.stack;
    Decimal34 result = {0};
    unsigned status = 0;
    if (wide_descriptor(stack)) {
        unsigned matrix = stack->bytes[0];
        ArenaMatrix shape = state->matrices[matrix];
        WideNorm norm = {state, matrix_base(state, matrix), frobenius};
        if (frobenius)
            status = d34_sqrt_dot_read(&result, wide_norm_pair, &norm, cells(shape));
        else {
            for (unsigned i = 0; i < shape.rows; ++i) {
                Decimal34 candidate;
                status |= d34_dot_read(&candidate, wide_norm_pair, &norm, shape.columns,
                                       D34_EXTENDED);
                if (d34_compare(&result, &candidate) < 0)
                    result = candidate;
                norm.base += shape.columns;
            }
        }
    } else {
        d34_unpack(&result, stack);
        result.negative = false;
    }
    wide_save_last(state);
    d34_pack(stack, &result, 0);
    state->calc->lift = 1;
    return complete_arithmetic(state, status);
}

static unsigned wide_matrix_transpose(FeasibleCalculator *state, unsigned matrix)
{
    ArenaMatrix shape = state->matrices[matrix];
    unsigned base = matrix_base(state, matrix);
    uint8_t visited[(FC_ARENA_SLOTS + 7) / 8] = {0};
    for (unsigned start = 0; start < cells(shape); ++start) {
        if (visited[start / 8] & (1u << (start % 8)))
            continue;
        unsigned cell = start;
        FcStoredValue carry = *(const FcStoredValue *)slot(state, base + cell);
        do {
            visited[cell / 8] |= 1u << (cell % 8);
            unsigned next = (cell % shape.columns) * shape.rows + cell / shape.columns;
            FcStoredValue *address = (FcStoredValue *)slot(state, base + next);
            FcStoredValue saved = *address;
            *address = carry;
            set_slot_pivot(state, base + next, 0);
            carry = saved;
            cell = next;
        } while (cell != start);
    }
    state->matrices[matrix] = (ArenaMatrix){shape.columns, shape.rows};
    state->calc->lift = 1;
    return FC_OK;
}

static unsigned wide_matrix_block(FeasibleCalculator *state, unsigned matrix, bool expand)
{
    ArenaMatrix shape = state->matrices[matrix];
    unsigned rows = shape.rows, columns = shape.columns;
    if ((expand ? rows : columns) & 1u)
        return FC_MATRIX_ARGUMENT;
    unsigned base = matrix_base(state, matrix);
    unsigned width = expand ? 2 * columns : columns / 2;
    if (expand) {
        unsigned status = resize(state, state->registers, matrix, rows, width);
        if (status)
            return status;
        for (unsigned row = rows; row--;)
            for (unsigned col = 0; col < columns; ++col)
                move_slot(state, base + row * width + col, base + row * columns + col);
        unsigned half = rows / 2;
        for (unsigned row = 0; row < rows; ++row) {
            FC_PROGRESS();
            unsigned partner = row < half ? row + half : row - half;
            for (unsigned col = 0; col < columns; ++col) {
                Decimal34 value;
                d34_unpack(&value, (const FcStoredValue *)slot(state, base + partner * width + col));
                if (row < half && value.digit[0])
                    value.negative ^= 1;
                d34_pack((FcStoredValue *)slot(state, base + row * width + columns + col), &value, 0);
            }
        }
    } else {
        for (unsigned row = 0; row < rows; ++row)
            for (unsigned col = 0; col < width; ++col) {
                unsigned destination = base + row * width + col;
                move_slot(state, destination, base + row * columns + col);
                set_slot_pivot(state, destination, 0);
            }
        resize(state, state->registers, matrix, rows, width);
    }
    state->calc->lift = 1;
    return FC_OK;
}

__attribute__((noinline))
static unsigned wide_complex_arithmetic(FeasibleCalculator *state, unsigned command, bool drop)
{
    FcStoredValue *stack = state->snapshot.stack, *imaginary = state->snapshot.imaginary;
    if (wide_descriptor(stack) || (drop && wide_descriptor(&stack[1])))
        return FC_MATRIX_TEST_ERROR;
    D34Complex a, b, result;
    D34ComplexOp operation;
    d34_unpack(&b.real, stack);
    d34_unpack(&b.imag, imaginary);
    if (drop) {
        d34_unpack(&a.real, &stack[1]);
        d34_unpack(&a.imag, &imaginary[1]);
    } else {
        a = b;
    }
    switch (command) {
    case PLUS: operation = D34_C_ADD; break;
    case MINUS: operation = D34_C_SUBTRACT; break;
    case MULTIPLY: case SQUARE: operation = D34_C_MULTIPLY; break;
    case RECIPROCAL:
        a = (D34Complex){.real = {.digit = {1}}};
        /* Fall through. */
        __attribute__((fallthrough));
    case DIVIDE: operation = D34_C_DIVIDE; break;
    case ABSOLUTE: operation = D34_C_ABS; break;
    case E_TO_X: operation = D34_C_EXP; break;
    case TEN_TO_X: operation = D34_C_EXP10; break;
    case LN: operation = D34_C_LN; break;
    case LOG: operation = D34_C_LOG10; break;
    case POWER: operation = D34_C_POWER; break;
    case SIN: case COS: case TAN: case ASIN: case ACOS: case ATAN:
        operation = D34_C_SIN + (command - SIN);
        break;
    case SINH: case COSH: case TANH: case ASINH: case ACOSH: case ATANH:
        operation = D34_C_SINH + (command - SINH);
        break;
    case SQRT: operation = D34_C_SQRT; break;
    default: return FC_WIDE_UNAVAILABLE;
    }
    unsigned status = d34_complex(&result, &a, &b, operation);
    if (status == D34_DOMAIN)
        return FC_DIVIDE_ZERO;
    if (status == D34_PHASE_LIMIT)
        return FC_WIDE_UNAVAILABLE;
    wide_save_last(state);
    d34_pack(stack, &result.real, 0);
    d34_pack(imaginary, &result.imag, 0);
    if (drop)
        wide_drop(state);
    state->calc->lift = 1;
    state->calc->retain_imaginary_entry = 0;
    return complete_arithmetic(state, status);
}

/* Preserve the caller's calculator frame while allowing program writes to
 * registers, matrices, and user flags to survive each evaluation. */
static bool wide_evaluate_program(void *context, const Decimal34Stored *argument, Decimal34Stored *value)
{
    UserFunction *function = context;
    FeasibleCalculator *state = function->state;
    Calculator *calc = state->calc;
    RetainedCalculator saved = state->snapshot;
    uint16_t saved_user_flags = state->user_flags;
    ProgramRun saved_run = state->run;
    const Decimal saved_cache = calc->stack[0];
    uint8_t saved_entry[sizeof(state->raw_entry)];
    for (unsigned i = 0; i < sizeof(saved_entry); ++i)
        saved_entry[i] = state->raw_entry[i];
    uint8_t saved_entering = calc->entering, saved_lift = calc->lift;
    uint8_t saved_format = state->format, saved_digits = calc->fix_digits;
    uint8_t saved_angle = calc->angle_mode, saved_error = state->error;
    uint8_t saved_view = state->temporary_view, saved_imag_entry = calc->retain_imaginary_entry;
    uint8_t saved_complex_mode = calc->complex_mode, saved_complex_flag = calc->complex_flag;
    uint8_t saved_input[] = {state->entry_digits, state->fraction, state->point, state->negative,
        state->exponent_digits, state->exponent_entry, state->exponent_negative, state->exponent};

    wide_set_complex(state, false);
    for (unsigned i = 0; i < 4; ++i)
        state->snapshot.stack[i] = *argument;
    calc->stack[0] = (Decimal){0};
    calc->entering = 0;
    calc->lift = 1;
    state->run = (ProgramRun){.pc = function->destination, .status = FC_RUNNING};
    unsigned error = 0;
    for (unsigned step = 0; state->run.status == FC_RUNNING && step < CALLBACK_STEP_LIMIT; ++step) {
        if (!poll_numerical(state, false))
            break;
        error = fc_step(state);
        if (error)
            break;
    }
    function->callback_error = error;
    bool success = !error && state->run.status == FC_IDLE && !wide_descriptor(state->snapshot.stack);
    if (success)
        *value = state->snapshot.stack[0];
    const unsigned complex_flag = 1u << 8;
    state->user_flags = (saved_user_flags & complex_flag) | (state->user_flags & ~complex_flag);
    state->snapshot = saved;
    state->run = saved_run;
    calc->stack[0] = saved_cache;
    for (unsigned i = 0; i < sizeof(saved_entry); ++i)
        state->raw_entry[i] = saved_entry[i];
    calc->entering = saved_entering;
    calc->lift = saved_lift;
    calc->angle_mode = saved_angle;
    calc->fix_digits = saved_digits;
    calc->retain_imaginary_entry = saved_imag_entry;
    calc->complex_mode = saved_complex_mode;
    calc->complex_flag = saved_complex_flag;
    state->entry_digits = saved_input[0];
    state->fraction = saved_input[1];
    state->point = saved_input[2];
    state->negative = saved_input[3];
    state->exponent_digits = saved_input[4];
    state->exponent_entry = saved_input[5];
    state->exponent_negative = saved_input[6];
    state->exponent = saved_input[7];
    state->format = saved_format;
    state->error = saved_error;
    state->temporary_view = saved_view;
    return success;
}

/* The 4 KiB core bank also holds the board loop and the user program's
 * active call frames. Check remaining space before starting a nested
 * controller or entering arithmetic from a numerical callback. */
static bool wide_workspace(unsigned bytes)
{
#ifdef FEASIBILITY_BOARD
    uintptr_t sp;
    __asm__ volatile("mov %0, sp" : "=r"(sp));
    return sp >= UINT32_C(0x200000) + 128 + bytes;
#else
    (void)bytes;
    return true;
#endif
}

static unsigned wide_numerical_command(FeasibleCalculator *state, unsigned command, unsigned label)
{
    FcStoredValue *stack = state->snapshot.stack;
    bool solve = command == FC_SOLVE;
    unsigned active = solve ? ROOT_ACTIVE : INTEGRAL_ACTIVE;
    unsigned outer = state->numerical;
    UserFunction function = {.state = state};
    if (wide_descriptor(stack) || wide_descriptor(&stack[1]))
        return FC_MATRIX_TEST_ERROR;
    if (outer & active)
        return FC_NUMERICAL_NESTING;
    if (!search_label(state, label, &function.destination))
        return FC_LABEL_MISSING;
    if (!wide_workspace(solve ? 1552 : 2112))
        return FC_STORAGE;

    state->numerical |= active;
    if (!outer)
        poll_numerical(state, true);
    WideNumericalResult result;
    if (solve)
        d34_solve(&result, wide_evaluate_program, &function, &stack[1], stack);
    else
        d34_integrate(&result, wide_evaluate_program, &function, &stack[1], stack,
                      state->format, state->calc->fix_digits);
    if (restore_numerical(state, outer))
        return FC_OK;
    if (function.callback_error)
        return function.callback_error;
    bool no_root = solve && (result.status == NUMERICAL_NO_CONVERGENCE ||
                             result.status == NUMERICAL_BUDGET_EXHAUSTED);
    if (result.status != NUMERICAL_OK && !no_root)
        return FC_DOMAIN;
    wide_save_last(state);
    stack[0] = result.value;
    stack[1] = result.other;
    if (solve)
        stack[2] = result.residual;
    if (state->calc->complex_mode)
        for (unsigned i = 0; i < 4; ++i)
            state->snapshot.imaginary[i] = (FcStoredValue){0};
    state->calc->lift = 1;
    state->calc->retain_imaginary_entry = 0;
    if (no_root) {
        if (state->run.status != FC_RUNNING)
            return FC_NO_ROOT;
        skip_next(state);
    }
    return FC_OK;
}

static unsigned wide_callback_workspace(FeasibleCalculator *state, unsigned command)
{
    if (!state->numerical)
        return FC_OK;
    unsigned required = 0;
    switch (command) {
    case FACTORIAL:
        /* Noninteger factorial keeps the gamma and logarithm frames live. */
        required = 2064;
        break;
    case SQRT: case POWER: case E_TO_X: case TEN_TO_X: case LN: case LOG:
    case SIN: case COS: case TAN: case ASIN: case ACOS: case ATAN:
    case SINH: case COSH: case TANH: case ASINH: case ACOSH: case ATANH:
    case ABSOLUTE: case TO_RECTANGULAR: case TO_POLAR:
    case COMBINATION: case PERMUTATION: case DELTA_PERCENT:
        required = state->calc->complex_mode ? 2720 : 2048;
        break;
    case FC_MATRIX_OP: case FC_MATRIX_STORE: case FC_MATRIX_RECALL:
    case FC_SIGMA_ADD: case FC_SIGMA_SUBTRACT: case FC_MEAN: case FC_STDDEV:
    case FC_REGRESSION: case FC_ESTIMATE:
        required = 2208;
        break;
    case FC_STORE_ADD: case FC_STORE_SUBTRACT: case FC_STORE_MULTIPLY: case FC_STORE_DIVIDE:
    case FC_RECALL_ADD: case FC_RECALL_SUBTRACT: case FC_RECALL_MULTIPLY: case FC_RECALL_DIVIDE:
        required = 1024;
        break;
    case PLUS: case MINUS: case MULTIPLY: case DIVIDE: case SQUARE: case RECIPROCAL:
    case PERCENT:
        required = (state->calc->complex_mode || wide_descriptor(state->snapshot.stack) ||
                    wide_descriptor(&state->snapshot.stack[1])) ? 2208 : 832;
        break;
    default:
        required = 640;
        break;
    }
    return wide_workspace(required) ? FC_OK : FC_STORAGE;
}

static unsigned wide_execute(FeasibleCalculator *state, unsigned command, unsigned operand)
{
    FcStoredValue *stack = state->snapshot.stack;
    Calculator *calc = state->calc;
    switch (command) {
    case FC_PI: {
        static const Decimal34 pi = {
            .digit = {3,1,4,1,5,9,2,6,5,3,5,8,9,7,9,3,2,3,8,4,6,2,6,4,3,3,8,3,2,7,9,5,0,3}
        };
        FcStoredValue stored;
        d34_pack(&stored, &pi, 0);
        if (calc->entering)
            calc->lift = 1;
        wide_recall(state, stored);
        return FC_OK;
    }
    case FC_SIGMA_ADD: case FC_SIGMA_SUBTRACT: case FC_SIGMA_CLEAR: case FC_SIGMA_RECALL:
    case FC_MEAN: case FC_STDDEV: case FC_REGRESSION: case FC_ESTIMATE:
        return wide_statistics(state, command);
    case FC_RANDOM_STORE:
        /* The stock generator uses a ten-digit seed in either build. */
        return store_random_seed(state, unpack_value((const uint8_t *)stack));
    case FC_RANDOM: case FC_RANDOM_RECALL: {
        FcStoredValue stored;
        pack_value((uint8_t *)&stored, random_seed_value(state, command));
        if (calc->entering)
            calc->lift = 1;
        wide_recall(state, stored);
        return FC_OK;
    }
    case FC_CLEAR_REGISTERS:
        for (unsigned i = 0; i < state->registers; ++i)
            *(FcStoredValue *)slot(state, i) = (FcStoredValue){0};
        *(FcStoredValue *)state->index_register = (FcStoredValue){0};
        return FC_OK;
    case FC_STORE: case FC_RECALL: case FC_EXCHANGE_REGISTER: case FC_DSE: case FC_ISG:
    case FC_STORE_ADD: case FC_STORE_SUBTRACT: case FC_STORE_MULTIPLY: case FC_STORE_DIVIDE:
    case FC_RECALL_ADD: case FC_RECALL_SUBTRACT: case FC_RECALL_MULTIPLY: case FC_RECALL_DIVIDE:
        return wide_register(state, command, operand);
    case ENTER:
        wide_lift(state);
        calc->retain_imaginary_entry = 0;
        calc->lift = 0;
        return FC_OK;
    case ENTER_IMAGINARY: case EXCHANGE_IMAGINARY: {
        if (wide_descriptor(stack) ||
            (command == ENTER_IMAGINARY && wide_descriptor(&stack[1])))
            return FC_MATRIX_TEST_ERROR;
        wide_set_complex(state, true);
        FcStoredValue real = *stack;
        if (command == ENTER_IMAGINARY) {
            *stack = stack[1];
            wide_drop(state);
        } else {
            *stack = state->snapshot.imaginary[0];
        }
        state->snapshot.imaginary[0] = real;
        calc->retain_imaginary_entry = 0;
        calc->lift = 1;
        return FC_OK;
    }
    case VIEW_IMAGINARY:
        if (calc->complex_mode && state->run.status != FC_RUNNING)
            state->temporary_view = FC_VIEW_IMAGINARY;
        return FC_OK;
    case CLEAR_X: case BACKSPACE:
        *stack = (FcStoredValue){0};
        calc->retain_imaginary_entry = calc->complex_mode;
        calc->lift = 0;
        return FC_OK;
    case LAST_X:
        wide_recall(state, state->snapshot.last_x);
        if (calc->complex_mode)
            state->snapshot.imaginary[0] = state->snapshot.last_imaginary;
        return FC_OK;
    case EXCHANGE: {
        FcStoredValue saved = stack[0];
        stack[0] = stack[1];
        stack[1] = saved;
        if (calc->complex_mode) {
            saved = state->snapshot.imaginary[0];
            state->snapshot.imaginary[0] = state->snapshot.imaginary[1];
            state->snapshot.imaginary[1] = saved;
        }
        calc->retain_imaginary_entry = 0;
        calc->lift = 1;
        return FC_OK;
    }
    case FC_ROLL_DOWN: case FC_ROLL_UP: {
        unsigned delta = command == FC_ROLL_DOWN ? 1 : 3;
        FcStoredValue *imaginary = state->snapshot.imaginary;
        FcStoredValue saved = *stack, saved_imaginary = *imaginary;
        unsigned i = 0;
        for (unsigned n = 0; n < 3; ++n) {
            unsigned next = (i + delta) & 3;
            stack[i] = stack[next];
            if (calc->complex_mode)
                imaginary[i] = imaginary[next];
            i = next;
        }
        stack[i] = saved;
        if (calc->complex_mode)
            imaginary[i] = saved_imaginary;
        calc->retain_imaginary_entry = 0;
        calc->lift = 1;
        return FC_OK;
    }
    case TO_POLAR: case TO_RECTANGULAR:
        return wide_coordinates(state, command == TO_RECTANGULAR);
    case CHS: case ABSOLUTE: case INTEGER_PART: case FRACTIONAL_PART: case FC_ROUND: {
        if (wide_descriptor(stack))
            return FC_MATRIX_TEST_ERROR;
        if (calc->complex_mode && command == ABSOLUTE)
            return wide_complex_arithmetic(state, command, false);
        Decimal34 x;
        d34_unpack(&x, stack);
        if (command == INTEGER_PART || command == FRACTIONAL_PART)
            wide_number_part(&x, command == FRACTIONAL_PART);
        else if (command == FC_ROUND) {
            int keep = calc->fix_digits + 1 + (state->format ? 0 : x.exponent);
            wide_round(&x, keep);
            if (x.exponent > 99)
                d34_unpack(&x, stack);
        } else if (x.digit[0])
            x.negative = command == CHS && !x.negative;
        if (command != CHS) {
            wide_save_last(state);
            calc->retain_imaginary_entry = 0;
            calc->lift = 1;
        }
        d34_pack(stack, &x, 0);
        return FC_OK;
    }
    case PLUS: case MINUS: case MULTIPLY: case DIVIDE: case SQRT: case SQUARE: case RECIPROCAL:
    case E_TO_X: case TEN_TO_X: case LN: case LOG: case POWER:
    case SIN: case COS: case TAN: case ASIN: case ACOS: case ATAN:
    case SINH: case COSH: case TANH: case ASINH: case ACOSH: case ATANH:
    case TO_RADIANS: case TO_DEGREES: case TO_HMS: case TO_HOURS:
    case PERCENT: case DELTA_PERCENT: case COMBINATION: case PERMUTATION: case FACTORIAL: {
        bool drop_y = command == PLUS || command == MINUS || command == MULTIPLY ||
                      command == DIVIDE || command == POWER ||
                      command == COMBINATION || command == PERMUTATION;
        bool x_matrix = wide_descriptor(&stack[0]), y_matrix = wide_descriptor(&stack[1]);
        if (x_matrix && y_matrix && command == MULTIPLY)
            return wide_matrix_product(state, false, false);
        if ((x_matrix || y_matrix) && (command == PLUS || command == MINUS || command == MULTIPLY))
            return wide_matrix_arithmetic(state, command);
        if ((x_matrix || y_matrix) && command == DIVIDE)
            return wide_matrix_divide(state);
        if (x_matrix && command == RECIPROCAL)
            return wide_matrix_inverse(state);
        if (calc->complex_mode &&
            (command == PLUS || command == MINUS || command == MULTIPLY || command == DIVIDE ||
             command == SQRT || command == SQUARE || command == RECIPROCAL || command == POWER ||
             command == LN || command == LOG || command == E_TO_X || command == TEN_TO_X ||
             (command >= SIN && command <= ATANH)))
            return wide_complex_arithmetic(state, command, drop_y);
        FcStoredValue one;
        if (command == RECIPROCAL)
            one = wide_from_integer(1);
        bool reads_y = drop_y || command == PERCENT || command == DELTA_PERCENT;
        const FcStoredValue *left = reads_y ? &stack[1] : command == RECIPROCAL ? &one : stack;
        unsigned operation = command == SQUARE ? MULTIPLY : command == RECIPROCAL ? DIVIDE : command;
        FcStoredValue result;
        unsigned status = wide_arithmetic(state, operation, &result, left, stack);
        if (status)
            return status;
        wide_save_last(state);
        stack[0] = result;
        if (drop_y)
            wide_drop(state);
        calc->retain_imaginary_entry = 0;
        calc->lift = 1;
        return FC_OK;
    }
    case FC_DIM:
        if (operand == FC_OPERAND_INDIRECT) {
            unsigned highest = wide_index(stack);
            return resize(state, highest < 1 ? 2 : highest + 1, 5, 0, 0);
        }
        break;
    case FC_MATRIX_DIMENSIONS:
        if (operand == FC_OPERAND_INDIRECT) {
            wide_recall(state, wide_from_integer(state->registers - 1));
            return FC_OK;
        }
        break;
    case FC_RECALL_RESULT:
        operand = state->result_matrix;
        break;
    case FC_STORE_RESULT:
        if (!wide_descriptor(stack))
            return FC_MATRIX_ARGUMENT;
        state->result_matrix = stack->bytes[0];
        return FC_OK;
    case FC_MATRIX_OP:
        if (operand == 5 || operand == 6)
            return wide_matrix_product(state, operand == 5, operand == 6);
        if (operand == 7 || operand == 8)
            return wide_matrix_norm(state, operand == 8);
        if (operand == 9)
            return wide_matrix_determinant(state);
        if (operand <= 1)
            return matrix_operation(state, operand);
        if (operand <= 4 && wide_descriptor(stack)) {
            unsigned matrix = stack->bytes[0];
            if (operand == 4)
                return wide_matrix_transpose(state, matrix);
            return wide_matrix_block(state, matrix, operand == 2);
        }
        return FC_MATRIX_ARGUMENT;
    case FC_MATRIX_STORE: case FC_MATRIX_RECALL: case FC_MATRIX_DESCRIPTOR: case FC_RESULT:
    case FC_MATRIX_STORE_STACK: case FC_MATRIX_RECALL_STACK: case FC_MATRIX_FILL:
        break;
    default:
        return FC_WIDE_UNAVAILABLE;
    }
    return wide_matrix(state, command, operand);
}
