// The controller of one intersection in the invented city: clock, plan, detector, link, lamps.
// It runs for ever. Same plan as citylab/engine.py, intersection with offset 45.
#include <stdint.h>

#define REG(n) (*(volatile uint32_t *)(0x20000000 + (n)))
#define LAMPS REG(0x00)      // written: 1 avenue green, 2 side green, 4 walk, 8 flash
#define HEARTBEAT REG(0x04)  // written once a second, for the watchdog
#define SECOND REG(0x10)     // seconds since the start
#define DETECTOR REG(0x14)   // vehicles waiting on the side street, or UNKNOWN
#define BUTTON REG(0x18)     // pedestrians have called
#define LINK REG(0x1c)       // 1 while the centre answers
#define UNKNOWN 0xffffffffu

enum { CYCLE = 90, GREEN = 50, CLEAR = 5, SIDE = 30, WALK = 15, OFFSET = 45, LOCAL_ERROR = 30, LINK_PATIENCE = 10 };
enum { RED = 0, AVENUE = 1, CROSS = 2, CROSS_WALK = 2 | 4 };

int main(void) {
  uint32_t last = UNKNOWN, silent = 0, skip = 0;
  for (;;) {
    uint32_t now;
    do now = SECOND; while (now == last);
    last = now;

    // Without the centre for a while, the controller keeps its own plan, out of step with the others.
    if (LINK == 1) silent = 0; else if (silent < LINK_PATIENCE) silent++;
    uint32_t local = silent == LINK_PATIENCE;
    uint32_t shift = OFFSET + (local ? LOCAL_ERROR : 0);
    uint32_t c = (now + CYCLE - shift % CYCLE) % CYCLE;

    uint32_t waiting = DETECTOR, called = BUTTON, lamps;
    if (c < GREEN) skip = 0;
    if (c == GREEN) skip = !local && waiting == 0 && !called;  // UNKNOWN is not zero
    if (c < GREEN || skip) lamps = AVENUE;
    else if (c < GREEN + CLEAR || c >= GREEN + CLEAR + SIDE) lamps = RED;
    else lamps = c < GREEN + CLEAR + WALK ? CROSS_WALK : CROSS;
    LAMPS = lamps;
    HEARTBEAT = now;
  }
}
