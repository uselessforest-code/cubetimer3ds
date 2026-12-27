#pragma once
#include <stdint.h>
#define SCRAMBLE_LEN 640
typedef enum { EV_333, EV_222, EV_444, EV_555, EV_666, EV_777, EV_OH, EV_3BLD, EV_4BLD, EV_5BLD,
               EV_PYRA, EV_SKEWB, EV_SQ1, EV_MEGA, EV_CLOCK,
               EV_RU, EV_LU, EV_CROSS, EV_F2L, EV_LSLL, EV_LL, EV_PLL, EV_COUNT } CubeEvent;
extern const char *const EVENT_NAMES[EV_COUNT];
void scramble_init(uint32_t seed);                 /* builds solver tables */
void scramble_generate(CubeEvent ev, char *out);       /* out: SCRAMBLE_LEN bytes */
int  event_cube_size(CubeEvent ev);
int  event_yellow_top(CubeEvent ev);           /* drill is scrambled with yellow on top */                    /* 2..7, or 0 if not an NxN cube */
/* net[face][row*n+col] = colour 0..5; face order U R F D L B */
void cube_net(int n, const char *scramble, uint8_t net[6][49]);

/* ---------- last-layer trainer: cases 0..20 are PLL, 21..77 are OLL 1..57 ---------- */
#define PLL_COUNT 21
#define OLL_COUNT 57
#define CASE_COUNT (PLL_COUNT + OLL_COUNT)
const char *case_name(int id);
const char *case_alg(int id);
void case_setup(int id, char *out);         /* face turns that create the case (for diagrams) */
void trainer_scramble(int id, char *out);   /* disguised scramble; needs scramble_init */
