/* Instantiate the numerical engine with a distinct set of internal symbols. */
#define FC_JOIN_(prefix, name) prefix##_##name
#define FC_JOIN(prefix, name) FC_JOIN_(prefix, name)
#ifdef FEASIBILITY_DECIMAL34
#define FC_ENGINE(name) FC_JOIN(wide, name)
#else
#define FC_ENGINE(name) FC_JOIN(classic, name)
#endif

#define fc_boot FC_ENGINE(fc_boot)
#define fc_checkpoint FC_ENGINE(fc_checkpoint)
#define fc_delete FC_ENGINE(fc_delete)
#define fc_display FC_ENGINE(fc_display)
#define fc_edit FC_ENGINE(fc_edit)
#define fc_execute FC_ENGINE(fc_execute)
#define fc_free_bytes FC_ENGINE(fc_free_bytes)
#define fc_instruction FC_ENGINE(fc_instruction)
#define fc_matrix_determinant FC_ENGINE(fc_matrix_determinant)
#define fc_matrix_get FC_ENGINE(fc_matrix_get)
#define fc_matrix_is_factored FC_ENGINE(fc_matrix_is_factored)
#define fc_matrix_set FC_ENGINE(fc_matrix_set)
#define fc_matrix_solve FC_ENGINE(fc_matrix_solve)
#define fc_resize FC_ENGINE(fc_resize)
#define fc_should_blink FC_ENGINE(fc_should_blink)
#define fc_step FC_ENGINE(fc_step)
#define fc_view_release FC_ENGINE(fc_view_release)
