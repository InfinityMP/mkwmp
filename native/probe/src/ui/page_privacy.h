// The privacy policy and the consent to it (ui/page_privacy.c; work package M3 of docs/native-ui/PHASE3-MOD-ONLINE.md,
// section 4.4): the page "privacy" and the sidebar entry Options > Privacy show the policy of the MKWMP server in use
// (GET /privacy, light Markdown, up to 256 KiB, through MkwUiApi.document_set) and the player's consent to it, given
// or withdrawn at once. ui/page_welcome.c shows the same consent rows as its last step.
#ifndef MKWMP_UI_PAGE_PRIVACY_H
#define MKWMP_UI_PAGE_PRIVACY_H

#include "../online/core.h"
#include "ui.h"

// Registers the page "privacy" (opened by the welcome's "Read the privacy policy") and the sidebar entry
// options/privacy at `order` (it replaces the placeholder ui/pages.c registered under that id). Forgets a policy read
// before. 1 done.
int mkwmp_page_privacy_register(int order);

// Adds or removes the sidebar entry options/privacy to follow the provider (play_on): shown only while MKWMP servers
// are the provider. Cheap when nothing changed; called by the builds that may change it and at registration.
void mkwmp_privacy_nav_sync(void);

// The build callback of both.
void page_privacy_build(const MkwUiBuilder *b, void *user);

// 1 when the consent holds on the server in use as far as this device knows: consent18 is set, and a server that keeps
// consent and said at the last sign-in that it has none from this player (or for the policy it has now) wins over the
// local flag (Launcher.Privacy.cs). Pure over the snapshot.
int page_privacy_accepted(const OnlineSnapshot *s);

// The consent's rows, for the welcome's last step and this page's second section. prefix makes the ids ("wl", "pv").
// with_text: the three paragraphs the player consents to and the line about the saved races; with_read: a row that
// opens the page "privacy". The switch is disabled until there is a profile on the server to keep the consent with.
// Withdrawing asks first (MkwUiBuilder.ask) where the runtime has it. The UI thread only.
void page_privacy_consent_rows(const MkwUiBuilder *b, const OnlineSnapshot *s, const char *prefix, int with_text,
                               int with_read);

// The policy last read, for a test: state 0 none, 1 loading, 2 read, 3 the server has none, 4 not reached; the version
// the server named ("" when none), and its length in bytes.
int page_privacy_policy_state(char *version, size_t cap, size_t *len);

#endif
