/* Stands for a game's .prx: something static, and a pointer. */
static int fixed = 313131;
static void *first;
int *lib_fixed(void) { return &fixed; }
void **lib_first(void) { return &first; }
