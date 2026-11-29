// Options > Servers and the page "hidden-servers" (work package M2 of docs/native-ui/PHASE3-MOD-ONLINE.md): the
// descriptors over online/servers.c. The server and the network are chosen in the start screen: in the game the page
// shows the same controls disabled, with one line of why.
#ifndef MKWMP_UI_PAGE_SERVERS_H
#define MKWMP_UI_PAGE_SERVERS_H

// Registers the page "hidden-servers" and the sidebar entry options/servers with its real build (an entry registered
// before under that id, a placeholder, is replaced; order is the position in the sidebar), and points the server list's
// files at <mod folder>/data. 1 done. Called by mkwmp_ui_pages_register after the Options page exists.
int mkwmp_page_servers_register(int order);

// The page starts with the provider (play_on: MKWMP when unset, else Nextendo) and shows that provider's rows: the
// servers, or the Nextendo account (ui/page_nextendo.c). hook runs on each build of the page (the UI thread): the
// Privacy entry follows the provider there (ui/page_privacy.c). NULL: none.
void mkwmp_servers_set_provider_hook(void (*hook)(void));

#endif
