#pragma once
#include "app.h"
/* Makes one of the page's own calls and returns the answer, to be freed. */
typedef char *(*mcp_call_t)(void *me, int post, const char *path, const char *form, int *status);
/* The answer to one message, to be freed; NULL: none is expected. */
char *mcp_answer(const char *body, mcp_call_t call, void *me);
