/* Your fast, hot-reloadable UI layer. No IRQs, DMA, or raw pointers here. */
#include <stdint.h>

#include "player_api.h"

static int32_t x;
static int32_t velocity;

__attribute__((export_name("setup"))) void setup(void) {
    x = 12;
    velocity = 3;
}

__attribute__((export_name("draw"))) void draw(uint32_t elapsed_ms) {
    (void)elapsed_ms;
    player_clear(0x10141CFFU);
    player_fill_rect(x, 88, 64, 64, 0x36D6FFFFU);
    player_fill_rect(96, 196, 48, 8, 0xFF4F8BFFU);

    x += velocity;
    if (x <= 0 || x >= 176) {
        velocity = -velocity;
    }
}
