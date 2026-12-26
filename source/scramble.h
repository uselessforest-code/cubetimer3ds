#pragma once
#include <stdint.h>
#define SCRAMBLE_LEN 640
typedef enum { EV_333, EV_222, EV_444, EV_555, EV_666, EV_777, EV_OH, EV_3BLD, EV_4BLD, EV_5BLD,
               EV_PYRA, EV_SKEWB, EV_SQ1, EV_MEGA, EV_CLOCK, EV_COUNT } CubeEvent;
extern const char *const EVENT_NAMES[EV_COUNT];
void scramble_init(uint32_t seed);                 /* builds solver tables */
void scramble_generate(CubeEvent ev, char *out);       /* out: SCRAMBLE_LEN bytes */
int  event_cube_size(CubeEvent ev);                    /* 2..7, or 0 if not an NxN cube */
/* net[face][row*n+col] = colour 0..5; face order U R F D L B */
void cube_net(int n, const char *scramble, uint8_t net[6][49]);
