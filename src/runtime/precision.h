#ifndef HP15C_PRECISION_H
#define HP15C_PRECISION_H

#include "runtime.h"

#define FC_CLASSIC_SIGNATURE UINT32_C(0x434a3130)
#define FC_WIDE_SIGNATURE UINT32_C(0x434a3334)

void fc_display_program(const void *state, unsigned position, char out[FC_DISPLAY_BYTES]);
unsigned classic_line_digits(void *state, bool increment);
unsigned wide_line_digits(void *state, bool increment);

bool classic_board_boot(void *state, Calculator *working);
void classic_board_checkpoint(void *state);
unsigned classic_board_execute(void *state, unsigned command, unsigned operand);
unsigned classic_board_edit(void *state, unsigned command, unsigned operand);
unsigned classic_board_delete(void *state);
unsigned classic_board_step(void *state);
bool classic_board_should_blink(const void *state);
unsigned classic_board_view_release(void *state, unsigned key);
unsigned classic_board_instruction(const void *state, unsigned offset, unsigned *command, unsigned *operand);
void classic_board_display(const void *state, char *out);
bool wide_board_boot(void *state, Calculator *working);
void wide_board_checkpoint(void *state);
unsigned wide_board_execute(void *state, unsigned command, unsigned operand);
unsigned wide_board_edit(void *state, unsigned command, unsigned operand);
unsigned wide_board_delete(void *state);
unsigned wide_board_step(void *state);
bool wide_board_should_blink(const void *state);
unsigned wide_board_view_release(void *state, unsigned key);
unsigned wide_board_instruction(const void *state, unsigned offset, unsigned *command, unsigned *operand);
void wide_board_display(const void *state, char *out);

#endif
