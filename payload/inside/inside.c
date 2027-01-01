/* This runs inside the game. memps puts it there piece by piece (overlay.c): no file, no HEN, no debugger.
 *
 * It is built for no system in particular, as games and Linux call functions alike on this processor. What it
 * uses of the system stands below and is looked up in the game's own libraries when it is put there. */
#include "inside.h"

int pthread_create(void **thread, const void *attr, void *(*fn)(void *), void *arg);
int pthread_detach(void *thread);
int usleep(unsigned us);

static inside_t *me;

/* In the place of scePadReadState. It is on the game's own thread, so nothing slow may happen here. What the
 * buttons are stands first in what the controller says, for one state as for a row of them. */
static int pad(int handle, void *data, int n) {
    int r = ((int (*)(int, void *, int))me->pad_real)(handle, data, n);
    if (r >= 0 && data) me->buttons = *(const uint32_t *)data;
    me->pads++;
    return r;
}

static void *life(void *a) {
    (void)a;
    me->state = INSIDE_RUNS;
    while (!me->stop) { me->beats++; usleep(16 * 1000); }
    me->state = INSIDE_ENDED;
    return 0;
}

__attribute__((visibility("default"))) int inside_start(inside_t *shared) {
    void *t = 0;
    me = shared;
    me->pad = (uint64_t)(uintptr_t)pad;
    me->error = pthread_create(&t, 0, life, 0);
    if (me->error) { me->state = INSIDE_FAILED; return me->error; }
    pthread_detach(t);
    return 0;
}
