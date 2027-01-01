/* A trainer: the same program with another page and with its values and changes inside. */
#pragma once
#include <stddef.h>
/* Calls the API as the page would. The answer is to be freed. */
typedef char *(*trainer_ask)(void *me, int post, const char *path, const char *form, int *status);
int  trainer_run(trainer_ask ask);      /* waits for the game, again and again. -1: there is nothing inside */
void trainer_number(int id, const char *v); /* the user's own number, kept for the next start of the game */
size_t trainer_json(char *out, size_t cap);
const char *trainer_game(void);
int  trainer_menu_only(void); /* it is used by the menu in the game alone, and nobody can open a page */
void trainer_leave(void);    /* puts everything back and ends, from a thread of its own */
void trainer_no_menu(void); /* the user has taken it out himself: not again until the next start of the game */
