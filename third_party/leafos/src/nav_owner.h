/* nav_owner.h — the one internal question the input path asks before it
 * follows a nav_hit: is a guest router driving this core? Not a public door;
 * only src/input.c and src/wasm_bridge.c name it. A native host with no bound
 * guest keeps the C fallback, so the same binary still works freestanding. */
#ifndef LEAFOS_NAV_OWNER_H
#define LEAFOS_NAV_OWNER_H

int lk_wasm_guest_routing(void);

#endif /* LEAFOS_NAV_OWNER_H */
