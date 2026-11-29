// The first-run welcome and the home screen's card while online play is not set up (ui/page_welcome.c; work package M3
// of docs/native-ui/PHASE3-MOD-ONLINE.md). The page "welcome": the network (MKWMP servers or Nextendo Network), then for
// MKWMP the server, a gamertag (its PIN shown once) and the consent to the privacy policy, for Nextendo the sign-in.
//
// The welcome step is NOT required (MKW_UI_WELCOME_REQUIRED unset): the start screen opens the page once per player
// profile and never holds Play, so offline play is never blocked; online play stays off until the step is DONE. The
// player leaves the page with Back or "Not Now" and finds it again on the home card, which is WARN while online play is
// not set up and hidden once it is.
#ifndef MKWMP_UI_PAGE_WELCOME_H
#define MKWMP_UI_PAGE_WELCOME_H

#include "ui.h"

// Registers the page "welcome", the welcome step
// "online" (DONE when online play is set up) and the home card "online-setup" at `home_order`, and follows the core's
// changes to keep the two in step. In the game the runtime keeps the step and the card and shows neither. 1 done.
int mkwmp_page_welcome_register(int home_order);

// 1 when online play is set up as far as this device knows: on Nextendo Network, an account is linked and chosen; on
// MKWMP servers, a server, a name with its PIN and the consent (which a server that keeps consent may have taken back
// at the last sign-in). Reads the mod's settings and the core's snapshot; any thread.
int mkwmp_welcome_ready(void);

// Sets the welcome step and the card after what changed (also called by the core on every change). Any thread.
void mkwmp_welcome_refresh(void);

#endif
