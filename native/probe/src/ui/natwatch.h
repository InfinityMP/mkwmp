// "No answer to the network check" (issue #46): a thread of its own looks at natcheck.h twice a second while the game is
// online, writes one line to mkwmp.log per NAT check, and when the game gave up on one (2318-0201) that got no reply at
// all, says so with the runtime's toast, once per run. Replies that did arrive never blame the player's network.
// Nothing runs offline: started at the first Online Play.
#ifndef MKWMP_UI_NATWATCH_H
#define MKWMP_UI_NATWATCH_H

// toasts: the runtime draws the mod's toasts (native mode), else the log alone. nextendo: whether the game plays on
// Nextendo Network now, whose check goes to other hosts and ports (asked at each failure). Once; later calls do
// nothing. 0: not started.
int natwatch_start(int toasts, int (*nextendo)(void));

#endif
