/* Shared program listing and key decoder. Included with board dispatch so
 * the linker can resolve the mode-specific calls in the same unit. */
static char *write_unsigned(char *out, unsigned value)
{
#ifdef HP15C_BOARD_CE
    if (value >= 1000)
        *out++ = '0' + value / 1000;
    if (value >= 100)
        *out++ = '0' + value / 100 % 10;
#else
    if (value >= 100)
        *out++ = '0' + value / 100;
#endif
    if (value >= 10)
        *out++ = '0' + value / 10 % 10;
    *out++ = '0' + value % 10;
    return out;
}
static const uint8_t program_codes[][2] = {
    [ENTER] = {36}, [PLUS] = {40}, [MINUS] = {30}, [EXCHANGE] = {34},
    [SQRT] = {11}, [MULTIPLY] = {20}, [DIVIDE] = {10},
    [LN] = {43,12}, [E_TO_X] = {12}, [LOG] = {43,13}, [TEN_TO_X] = {13},
    [SQUARE] = {43,11}, [POWER] = {14}, [RECIPROCAL] = {15},
    [SIN] = {23}, [COS] = {24}, [TAN] = {25},
    [ENTER_IMAGINARY] = {42,25}, [VIEW_IMAGINARY] = {42,24},
    [TO_RECTANGULAR] = {42,1}, [TO_POLAR] = {43,1},
    [TO_HMS] = {42,2}, [TO_HOURS] = {43,2},
    [TO_RADIANS] = {42,3}, [TO_DEGREES] = {43,3},
    [FC_PI] = {43,26}, [PERCENT] = {43,14}, [DELTA_PERCENT] = {43,15},
    [FC_RANDOM] = {42,36}, [FC_RANDOM_STORE] = {44,36}, [FC_RANDOM_RECALL] = {45,36},
    [FC_SIGMA_ADD] = {49}, [FC_SIGMA_SUBTRACT] = {43,49}, [FC_SIGMA_CLEAR] = {42,32},
    [FC_SIGMA_RECALL] = {45,49}, [FC_MEAN] = {43,0}, [FC_STDDEV] = {43,48},
    [FC_REGRESSION] = {42,49}, [FC_ESTIMATE] = {42,48},
    [SINH] = {42,22}, [COSH] = {42,22}, [TANH] = {42,22},
    [ASINH] = {43,22}, [ACOSH] = {43,22}, [ATANH] = {43,22},
    [COMBINATION] = {43,40}, [PERMUTATION] = {42,40},
    [INTEGER_PART] = {43,44}, [FRACTIONAL_PART] = {42,44},
    [ABSOLUTE] = {43,16}, [FC_ROUND] = {43,34},
    [FACTORIAL] = {42,0},
    [EXCHANGE_IMAGINARY] = {42,30},
    [ASIN] = {43,23}, [ACOS] = {43,24}, [ATAN] = {43,25},
    [CHS] = {16}, [BACKSPACE] = {35}, [CLEAR_X] = {43,35}, [LAST_X] = {43,36}, [EEX] = {26},
    [FC_POINT] = {48}, [FC_RETURN] = {43,32}, [FC_STOP] = {31},
    [FC_PAUSE] = {42,31}, [FC_TEST_ZERO] = {43,20}, [FC_TEST_LE] = {43,10},
    [FC_TEST] = {43,30},
    [FC_DEG] = {43,7}, [FC_RAD] = {43,8}, [FC_GRAD] = {43,9},
    [FC_LABEL] = {42,21}, [FC_GOTO] = {22}, [FC_CALL] = {32},
    [FC_STORE] = {44}, [FC_RECALL] = {45},
    [FC_EXCHANGE_REGISTER] = {42,4},
    [FC_STORE_ADD] = {44,40}, [FC_STORE_SUBTRACT] = {44,30},
    [FC_STORE_MULTIPLY] = {44,20}, [FC_STORE_DIVIDE] = {44,10},
    [FC_RECALL_ADD] = {45,40}, [FC_RECALL_SUBTRACT] = {45,30},
    [FC_RECALL_MULTIPLY] = {45,20}, [FC_RECALL_DIVIDE] = {45,10},
    [FC_FIX] = {42,7}, [FC_SCI] = {42,8}, [FC_ENG] = {42,9},
    [FC_SOLVE] = {42,10}, [FC_INTEGRATE] = {42,20},
    [FC_DIM] = {42,23}, [FC_MATRIX_STORE] = {44}, [FC_MATRIX_RECALL] = {45},
    [FC_MATRIX_DESCRIPTOR] = {45,16}, [FC_MATRIX_DIMENSIONS] = {45,23},
    [FC_RESULT] = {42,26}, [FC_MATRIX_OP] = {42,16}, [FC_RECALL_RESULT] = {45,26}, [FC_STORE_RESULT] = {44,26},
    [FC_CLEAR_REGISTERS] = {42,34}, [FC_MATRIX_STORE_STACK] = {44,43},
    [FC_MATRIX_RECALL_STACK] = {45,43}, [FC_MATRIX_FILL] = {44,16},
    [FC_SET_FLAG] = {43,4}, [FC_CLEAR_FLAG] = {43,5}, [FC_TEST_FLAG] = {43,6},
    [FC_DSE] = {42,5}, [FC_ISG] = {42,6},
    [FC_ROLL_DOWN] = {33}, [FC_ROLL_UP] = {43,33},
};

void fc_display_program(const void *raw, unsigned position, char out[FC_DISPLAY_BYTES])
{
    const CalculatorFrontend *state = raw;
    unsigned offset = 0, line = 0, command = 0, operand = 0;
    while (offset < position) {
        unsigned width = fc_instruction(state, offset, &command, &operand);
        if (!width)
            break;
        offset += width;
        ++line;
    }
    unsigned line_digits = line >= 1000 ? 4 : 3;
    for (unsigned i = line_digits; i--;) {
        out[i] = '0' + line % 10;
        line /= 10;
    }
    out += line_digits;
    if (!offset || offset != position) {
        *out = 0;
        return;
    }
    bool user = (command == FC_MATRIX_STORE || command == FC_MATRIX_RECALL) &&
                (operand & FC_MATRIX_USER);
    *out++ = user ? 'u' : '-';
    if (user)
        operand &= ~FC_MATRIX_USER;
    if (command < 10) {
        out = write_unsigned(out, command);
    } else if (command < sizeof(program_codes) / sizeof(program_codes[0]) &&
               program_codes[command][0]) {
        out = write_unsigned(out, program_codes[command][0]);
        if (program_codes[command][1] || command == FACTORIAL || command == FC_MEAN) {
            *out++ = ',';
            out = write_unsigned(out, program_codes[command][1]);
        }
        if (command >= SINH && command <= ATANH) {
            *out++ = ',';
            out = write_unsigned(out, 23 + (command - SINH) % 3);
        }
        if ((command >= FC_LABEL && command <= FC_MATRIX_OP) ||
            (command >= FC_SET_FLAG && command <= FC_TEST_FLAG) ||
            command == FC_DSE || command == FC_ISG || command == FC_TEST ||
            (command >= FC_EXCHANGE_REGISTER && command <= FC_RECALL_DIVIDE) ||
            (command >= FC_MATRIX_STORE_STACK && command <= FC_MATRIX_FILL)) {
            if (operand == FC_OPERAND_I || operand == FC_OPERAND_INDIRECT) {
                *out++ = ',';
                *write_unsigned(out, operand == FC_OPERAND_I ? 25 : 24) = 0;
                return;
            }
            unsigned dotted_base = 0;
            if (command == FC_STORE || command == FC_RECALL || command == FC_DSE || command == FC_ISG ||
                (command >= FC_EXCHANGE_REGISTER && command <= FC_RECALL_DIVIDE))
                dotted_base = FC_DOTTED_REGISTER;
            if (command >= FC_EXCHANGE_REGISTER && command <= FC_RECALL_DIVIDE &&
                operand >= FC_REGISTER_MATRIX && operand < FC_REGISTER_MATRIX + 5)
                operand += 11 - FC_REGISTER_MATRIX;
            if ((command >= FC_DIM && command < FC_MATRIX_OP) ||
                (command >= FC_MATRIX_STORE_STACK && command <= FC_MATRIX_FILL))
                operand += 11;
            if ((command == FC_LABEL || command == FC_GOTO || command == FC_CALL ||
                 command == FC_SOLVE || command == FC_INTEGRATE)) {
                dotted_base = FC_DOTTED_LABEL;
                if (operand >= FC_LABEL_A && operand <= FC_LABEL_E)
                    operand += 11 - FC_LABEL_A;
            }
            *out++ = ',';
            if (dotted_base && operand >= dotted_base && operand < dotted_base + 10) {
                *out++ = ' ';
                *out++ = '.';
                operand -= dotted_base;
            }
            out = write_unsigned(out, operand);
        }
    } else {
        *out++ = '?';
    }
    *out = 0;
}



static unsigned line_digits(void *state, bool increment)
{
    return wide_precision ? wide_line_digits(state, increment) :
                           classic_line_digits(state, increment);
}
enum { CONTACT_COS = 13, CONTACT_BACKSPACE = 24, CONTACT_RCL = 34 };
static unsigned instruction_width(const CalculatorFrontend *state, unsigned offset)
{
    unsigned command, operand;
    return fc_instruction(state, offset, &command, &operand);
}
static bool previous_line(const CalculatorFrontend *state, unsigned position, unsigned *previous)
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
static bool line_offset(const CalculatorFrontend *state, unsigned line, unsigned *position)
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
static void finish_entry(Calculator *calc)
{
    if (calc->entering) {
        calc->entering = 0;
        calc->lift = 1;
    }
}
static unsigned select_line(CalculatorFrontend *state, unsigned line)
{
    unsigned offset;
    if (!line_offset(state, line, &offset))
        return FC_LABEL_MISSING;
    if (state->editing)
        state->edit_at = offset;
    else {
        finish_entry(state->calc);
        state->run = (ProgramRun){.pc = offset};
    }
    return FC_OK;
}
static bool register_operand(unsigned command)
{
    return command == FC_STORE || command == FC_RECALL ||
           command == FC_DSE || command == FC_ISG ||
           (command >= FC_EXCHANGE_REGISTER && command <= FC_RECALL_DIVIDE);
}
static bool is_matrix_descriptor(Decimal value)
{
    return value.scale == MATRIX_DESCRIPTOR_SCALE && value.mantissa >= 0 && value.mantissa < 5;
}
static unsigned submit_key(CalculatorFrontend *state, unsigned command, unsigned operand)
{
    state->error = state->editing ? fc_edit(state, command, operand)
                                  : fc_execute(state, command, operand);
    return state->error;
}
static unsigned fc_contact(CalculatorFrontend *state, unsigned contact)
{
    enum { KEY_RS = 128, KEY_SST, KEY_GSB, KEY_RDOWN, LINE_PREFIX, HYP_PREFIX, INVERSE_HYP_PREFIX,
           DOTTED_PREFIX = 128 };
    static const uint8_t keys[40] = {
        SQRT,E_TO_X,TEN_TO_X,POWER,RECIPROCAL,CHS,7,8,9,DIVIDE,
        KEY_SST,GTO,SIN,COS,TAN,EEX,4,5,6,MULTIPLY,
        KEY_RS,KEY_GSB,KEY_RDOWN,EXCHANGE,[CONTACT_BACKSPACE] = BACKSPACE,ENTER,1,2,3,MINUS,
        INVALID_KEY,SHIFT,SHIFT_G,STO,[CONTACT_RCL] = RCL,INVALID_KEY,0,FC_POINT,FC_SIGMA_ADD,PLUS
    };
    if (contact >= sizeof(keys))
        return FC_UNSUPPORTED;
    unsigned command = keys[contact];
    if (state->run.status == FC_RUNNING || state->run.status == FC_TIMED_PAUSE) {
        state->run.status = FC_PAUSED;
        return FC_OK;
    }
    if (contact == CONTACT_BACKSPACE && !state->shift && !state->prefix &&
        fc_should_blink(state)) {
        state->user_flags &= ~FC_OVERFLOW_FLAG;
        return FC_OK;
    }
    unsigned previous_view = state->temporary_view;
    state->temporary_view = 0;
    if (state->error) {
        state->error = FC_OK;
        return FC_OK;
    }
    state->error = FC_OK;
    if (command == SHIFT || command == SHIFT_G) {
        state->shift = command == SHIFT ? 1 : 2;
        if (wide_precision && command == SHIFT && fc_mantissa_view(previous_view))
            state->temporary_view = previous_view;
        return FC_OK;
    }
    if (command == BACKSPACE && state->shift == 1) {
        state->shift = state->prefix = 0;
        if (state->editing)
            return FC_OK;
        if (is_matrix_descriptor(state->calc->stack[0]))
            return state->error = FC_MATRIX_TEST_ERROR;
        finish_entry(state->calc);
        if (!wide_precision)
            state->temporary_view = FC_VIEW_MANTISSA;
        else if (previous_view == FC_VIEW_MANTISSA)
            state->temporary_view = FC_VIEW_MANTISSA_PINNED;
        else if (previous_view >= FC_VIEW_MANTISSA_PINNED && previous_view < FC_VIEW_MANTISSA_LAST)
            state->temporary_view = previous_view + 1;
        else if (previous_view != FC_VIEW_MANTISSA_LAST)
            state->temporary_view = FC_VIEW_MANTISSA;

        return FC_OK;
    }
    if (state->prefix) {
        unsigned prefix = state->prefix;
        if (prefix == HYP_PREFIX || prefix == INVERSE_HYP_PREFIX) {
            state->prefix = state->shift = 0;
            if (command >= SIN && command <= TAN)
                return submit_key(state, command - SIN +
                                  (prefix == HYP_PREFIX ? SINH : ASINH), 0);
            return state->error = FC_UNSUPPORTED;
        }
        if (prefix == LINE_PREFIX && command < 10) {
            state->line_number = 10 * state->line_number + command;
            if (line_digits(state, true) < 3)
                return FC_OK;
            state->prefix = 0;
            return state->error = select_line(state, state->line_number);
        }
        if (prefix == FC_GOTO && command == CHS) {
            state->prefix = LINE_PREFIX;
            state->line_number = 0;
            line_digits(state, false);
            return FC_OK;
        }
        if (prefix != LINE_PREFIX && (prefix & DOTTED_PREFIX)) {
            state->prefix = state->shift = 0;
            prefix &= ~DOTTED_PREFIX;
            if (command >= 10)
                return state->error = FC_UNSUPPORTED;
            unsigned base = register_operand(prefix)
                            ? FC_DOTTED_REGISTER : FC_DOTTED_LABEL;
            return submit_key(state, prefix, base + command);
        }
        if (command == FC_POINT &&
            (register_operand(prefix) || prefix == FC_LABEL ||
             prefix == FC_GOTO || prefix == FC_CALL || prefix == FC_SOLVE || prefix == FC_INTEGRATE)) {
            state->prefix |= DOTTED_PREFIX;
            state->shift = 0;
            return FC_OK;
        }
        unsigned operand_shift = state->shift;
        state->prefix = state->shift = 0;
        if (operand_shift == 2 && (prefix == FC_STORE || prefix == FC_RECALL) &&
            (contact < 5 || command == COS))
            return submit_key(state, prefix == FC_STORE ? FC_MATRIX_STORE_STACK : FC_MATRIX_RECALL_STACK,
                              command == COS ? FC_OPERAND_INDIRECT : contact);
        if (prefix == FC_STORE && command == CHS) {
            state->prefix = FC_MATRIX_FILL;
            return FC_OK;
        }
        if (command == COS && (prefix == FC_DIM || prefix == FC_MATRIX_DIMENSIONS))
            return submit_key(state, prefix, FC_OPERAND_INDIRECT);
        if (command == ENTER && (prefix == FC_STORE || prefix == FC_RECALL))
            return submit_key(state, prefix == FC_STORE ? FC_RANDOM_STORE : FC_RANDOM_RECALL, 0);
        if (command == FC_SIGMA_ADD && prefix == FC_RECALL)
            return submit_key(state, FC_SIGMA_RECALL, 0);
        if ((prefix == FC_STORE || prefix == FC_RECALL) &&
            (command == PLUS || command == MINUS || command == MULTIPLY || command == DIVIDE)) {
            unsigned operation = command <= MINUS ? command - PLUS : 2 + command - MULTIPLY;
            state->prefix = (prefix == FC_STORE ? FC_STORE_ADD : FC_RECALL_ADD) + operation;
            return FC_OK;
        }
        if (command == TAN &&
            (register_operand(prefix) || prefix == FC_GOTO || prefix == FC_CALL ||
             (prefix >= FC_FIX && prefix <= FC_ENG) || prefix == FC_DIM ||
             prefix == FC_MATRIX_DIMENSIONS ||
             (prefix >= FC_SET_FLAG && prefix <= FC_TEST_FLAG)))
            return submit_key(state, prefix, FC_OPERAND_I);
        if (command == COS && register_operand(prefix))
            return submit_key(state, prefix, FC_OPERAND_INDIRECT);
        if (prefix == FC_RECALL && (command == CHS || command == SIN)) {
            state->prefix = command == CHS ? FC_MATRIX_DESCRIPTOR : FC_MATRIX_DIMENSIONS;
            return FC_OK;
        }
        if ((prefix == FC_STORE || prefix == FC_RECALL) && command == EEX)
            return submit_key(state, prefix == FC_STORE ? FC_STORE_RESULT : FC_RECALL_RESULT, 0);
        if (command < 10 && (prefix < FC_DIM || prefix == FC_MATRIX_OP || register_operand(prefix) ||
                             prefix == FC_TEST ||
                             (prefix >= FC_SET_FLAG && prefix <= FC_TEST_FLAG)) && prefix != LINE_PREFIX)
            return submit_key(state, prefix, command);
        if (contact < 5) {
            if (prefix == FC_MATRIX_FILL)
                return submit_key(state, prefix, contact);
            if (prefix == FC_STORE || prefix == FC_RECALL)
                return submit_key(state, prefix == FC_STORE ? FC_MATRIX_STORE : FC_MATRIX_RECALL,
                                  contact | (state->user_mode ? FC_MATRIX_USER : 0));
            if (prefix >= FC_EXCHANGE_REGISTER && prefix <= FC_RECALL_DIVIDE)
                return submit_key(state, prefix, FC_REGISTER_MATRIX + contact);
            if (prefix >= FC_DIM && prefix < FC_MATRIX_OP)
                return submit_key(state, prefix, contact);
            if (prefix == FC_LABEL || prefix == FC_GOTO || prefix == FC_CALL ||
                prefix == FC_SOLVE || prefix == FC_INTEGRATE)
                return submit_key(state, prefix, FC_LABEL_A + contact);
        }
        return state->error = FC_UNSUPPORTED;
    }

    unsigned shift = state->shift;
    state->shift = 0;
    if (state->user_mode && contact < 5 && shift < 2)
        shift ^= 1;
    if (command == GTO && shift) {
        state->prefix = shift == 1 ? HYP_PREFIX : INVERSE_HYP_PREFIX;
        return FC_OK;
    }
    if (command == KEY_RS) {
        if (shift == 2) {
            if (state->editing) {
                state->editing = 0;
                state->run = (ProgramRun){.pc = state->edit_at};
            } else {
                state->editing = 1;
                state->edit_at = state->run.pc;
                state->run = (ProgramRun){0};
            }
        } else if (state->editing) {
            return submit_key(state, shift == 1 ? FC_PAUSE : FC_STOP, 0);
        } else if (shift == 1) {
            return submit_key(state, FC_PAUSE, 0);
        } else {
            state->run.status = FC_RUNNING;
        }
        return FC_OK;
    }
    if (command == KEY_SST) {
        if (shift == 1) {
            state->prefix = FC_LABEL;
        } else if (shift == 2) {
            unsigned position = state->editing ? state->edit_at : state->run.pc;
            unsigned previous;
            if (!previous_line(state, position, &previous))
                return state->error = FC_PROGRAM;
            if (!position)
                previous = state->program_length;
            if (state->editing)
                state->edit_at = previous;
            else
                state->run.pc = previous;
        } else if (state->editing) {
            if (state->edit_at == state->program_length) {
                state->edit_at = 0;
            } else {
                unsigned width = instruction_width(state, state->edit_at);
                if (!width)
                    return state->error = FC_PROGRAM;
                state->edit_at += width;
            }
        } else {
            state->run.status = FC_RUNNING;
            unsigned error = fc_step(state);
            if (state->run.status == FC_RUNNING || state->run.status == FC_TIMED_PAUSE)
                state->run.status = FC_PAUSED;
            return error;
        }
        return FC_OK;
    }
    if (command == KEY_RDOWN) {
        if (shift != 1)
            return submit_key(state, shift == 2 ? FC_ROLL_UP : FC_ROLL_DOWN, 0);
        if (state->editing)
            state->program_length = state->edit_at = 0;
        state->run = (ProgramRun){0};
        return FC_OK;
    }
    if (command == KEY_GSB) {
        if (shift == 1)
            return submit_key(state, FC_SIGMA_CLEAR, 0);
        if (shift == 2)
            return submit_key(state, FC_RETURN, 0);
        state->prefix = FC_CALL;
        return FC_OK;
    }
    if (shift == 2) {
        if (command == RCL) {
            finish_entry(state->calc);
            state->temporary_view = FC_VIEW_MEMORY;
            return FC_OK;
        }
        if (command >= 4 && command <= 6) {
            state->prefix = FC_SET_FLAG + command - 4;
            return FC_OK;
        }
        if (command == MINUS) {
            state->prefix = FC_TEST;
            return FC_OK;
        }
        if (command == 1) command = TO_POLAR;
        else if (command == 0) command = FC_MEAN;
        else if (command == 2) command = TO_HOURS;
        else if (command == 3) command = TO_DEGREES;
        else if (command == EEX) command = FC_PI;
        else if (command == POWER) command = PERCENT;
        else if (command == RECIPROCAL) command = DELTA_PERCENT;
        else if (command == PLUS) command = COMBINATION;
        else if (command == STO) command = INTEGER_PART;
        else if (command == EXCHANGE) command = FC_ROUND;
        else if (command == CHS) command = ABSOLUTE;
        else if (command == SQRT) command = SQUARE;
        else if (command == E_TO_X) command = LN;
        else if (command == TEN_TO_X) command = LOG;
        else if (command == ENTER) command = LAST_X;
        else if (command == BACKSPACE) command = CLEAR_X;
        else if (command == MULTIPLY) command = FC_TEST_ZERO;
        else if (command == DIVIDE) command = FC_TEST_LE;
        else if (command == FC_SIGMA_ADD) command = FC_SIGMA_SUBTRACT;
        else if (command == FC_POINT) command = FC_STDDEV;
        else if (command >= 7 && command <= 9) command = FC_DEG + command - 7;
        else if (command >= SIN && command <= TAN) command += ASIN - SIN;
        else return FC_UNSUPPORTED;
    } else if (shift == 1) {
        if (command == EXCHANGE)
            return submit_key(state, FC_CLEAR_REGISTERS, 0);
        if (command == ENTER || command == FC_SIGMA_ADD || command == FC_POINT)
            return submit_key(state, command == ENTER ? FC_RANDOM :
                              command == FC_SIGMA_ADD ? FC_REGRESSION : FC_ESTIMATE, 0);
        if (command == 4) {
            state->prefix = FC_EXCHANGE_REGISTER;
            return FC_OK;
        }
        if (command == 5 || command == 6) {
            state->prefix = command == 5 ? FC_DSE : FC_ISG;
            return FC_OK;
        }
        if (command == 0)
            return submit_key(state, FACTORIAL, 0);
        if (command == 1)
            return submit_key(state, TO_RECTANGULAR, 0);
        if (command == 2)
            return submit_key(state, TO_HMS, 0);
        if (command == 3)
            return submit_key(state, TO_RADIANS, 0);
        if (command == PLUS)
            return submit_key(state, PERMUTATION, 0);
        if (command == STO)
            return submit_key(state, FRACTIONAL_PART, 0);
        if (command == TAN || command == COS || command == MINUS)
            return submit_key(state, command == TAN ? ENTER_IMAGINARY :
                                     command == COS ? VIEW_IMAGINARY : EXCHANGE_IMAGINARY, 0);
        if (command == RCL) {
            if (state->calc->entering)
                state->calc->lift = 1;
            state->calc->entering = 0;
            state->user_mode ^= 1;
            return FC_OK;
        }
        if (command == DIVIDE || command == MULTIPLY) {
            state->prefix = command == DIVIDE ? FC_SOLVE : FC_INTEGRATE;
            return FC_OK;
        }
        if (command == SIN || command == EEX || command == CHS) {
            state->prefix = command == SIN ? FC_DIM : command == EEX ? FC_RESULT : FC_MATRIX_OP;
            return FC_OK;
        }
        if (contact < 5)
            return submit_key(state, FC_CALL, FC_LABEL_A + contact);
        if (command >= 7 && command <= 9) {
            state->prefix = FC_FIX + command - 7;
            return FC_OK;
        }
        return FC_UNSUPPORTED;
    }
    if (command == STO || command == RCL || command == GTO) {
        state->prefix = command == STO ? FC_STORE : command == RCL ? FC_RECALL : FC_GOTO;
        return FC_OK;
    }
    if (command == BACKSPACE && state->editing)
        return state->error = fc_delete(state);
    return submit_key(state, command, 0);
}
