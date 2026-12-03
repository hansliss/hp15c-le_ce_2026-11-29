#ifndef HP15C_FEASIBILITY_PROGRESS_H
#define HP15C_FEASIBILITY_PROGRESS_H

#ifdef FEASIBILITY_BOARD
void fc_board_progress(void);
#define FC_PROGRESS() fc_board_progress()
#else
#define FC_PROGRESS() ((void)0)
#endif

#endif
