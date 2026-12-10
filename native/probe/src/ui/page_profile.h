// Options > Profile (ui/page_profile.c): the player's MKWMP name and PIN on the server in use.
#ifndef MKWMP_UI_PAGE_PROFILE_H
#define MKWMP_UI_PAGE_PROFILE_H

#include "ui.h"

#include <stddef.h>

struct OnlineSnapshot;

// Registers (or, over the placeholder ui/pages.c registered, replaces) the sidebar entry "options/profile". 1 done.
int page_profile_register(int order);
// Where the account is kept, for a line of text: the Identity Provider the server names (its name, else its address),
// or the server itself.
void mkwmp_account_where(const struct OnlineSnapshot *s, char *out, size_t cap);
// The entry's build callback.
void page_profile_build(const MkwUiBuilder *b, void *user);
// The line the page shows for how an account action ended (AccountResult, AccountOp of online/account.h), English
// until the catalogs; "" for a result that says nothing. {name}, {server}, {n} (minutes to wait) and {detail} (the
// server's own words) are still in it: the page fills them in. Pure.
const char *page_profile_result_text(int result, int op);
// The same line filled in, into out. Pure.
void page_profile_result_line(int result, int op, const char *name, const char *server, int retry_after,
                              const char *detail, char *out, size_t cap);

#endif
