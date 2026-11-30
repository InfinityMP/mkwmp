// Friends, as descriptors (docs/native-ui/PHASE3-MOD-ONLINE.md, work package M4; section 8, D5: a page first):
//   - the page "friends", a right-side drawer (MKW_UI_PRESENT_DRAWER: the friends icon, "Friends" and "N of M online"
//     in its header; the old launcher's friends panel), and the same content as the entry Friends of the page "online".
//     On MKWMP servers: add by gamertag, REQUESTS, FRIENDS, SENT (online/friendsvc.h). While PLAY goes to Nextendo
//     Network: the account's friend code, add by friend code, REQUESTS, FRIENDS, SENT, PLAYERS YOU MET
//     (online/nx_friends.h). Which one: the network chosen in Options > Servers (play_on);
//   - the home screen: the dock icon "friends" and the home bar's shortcut "friends-y" ((Y) Friends: Y opens the
//     drawer), both with the requests waiting as their badge. A runtime from before shortcuts refuses that one and
//     reads no drawer field: there the dock icon opens Friends as a page (with its own title and count);
//   - Options > Notifications: the three switches (notify_online, notify_playing, notify_requests) and a test;
//   - the toasts for what is new in an MKWMP server's list (Nextendo's own come through ui/page_nextendo.c).
// A port of the launcher's FriendsPanelModel. A build copies a view and queues what the player asked for.
#ifndef MKWMP_UI_PAGE_FRIENDS_H
#define MKWMP_UI_PAGE_FRIENDS_H

#include "ui.h"

#include "../online/nx_friends.h"

// Replaces ui/pages.c's placeholders (the page "friends", the dock item, options/notifications at
// notifications_order), adds the side entry and the entry online/friends at online_order, and starts the friends
// service on the running core. 1 done.
int mkwmp_page_friends_register(int notifications_order, int online_order);
// The Nextendo variant from a given account and list: what the page builds while PLAY goes there. Its own entry for
// the tests, which have no provider to sign in to.
void mkwmp_page_friends_build_nx(const MkwUiBuilder *b, const NxView *account, const NxFriendsView *view);
// The badges and the count from the lists as they are now (the friends service calls it at every change). Any thread.
void mkwmp_page_friends_badges(void);

#endif
