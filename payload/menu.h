/* The menu over the game: what it shows, made into a picture. It knows neither the game nor the screen. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { MENU_CHANGE, MENU_VALUE, MENU_CHEAT, MENU_TRAINER, MENU_PAGES };
typedef struct {
    int  page, id;
    int  on, able, button; /* button: does something once, and isn't on afterwards */
    char name[96], note[120];
} menu_item_t;

/* One picture of w x h points, four bytes each (red first). `buttons` are those held now, as the controller has
 * them; secs since the last one. Returns which item was pressed, -1 for none, -2 to close the menu. */
int  menu_draw(uint32_t *out, int w, int h, uint32_t buttons, float secs, const char *title, const char *said, const menu_item_t *item, int n);
void menu_fresh(void); /* it was just opened */
void menu_brand(const char *name); /* in place of "memps" */

#ifdef __cplusplus
}
#endif
