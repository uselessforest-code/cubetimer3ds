#include "scramble.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const EVENT_NAMES[EV_COUNT] = {"3x3","2x2","4x4","5x5","6x6","7x7","3x3 OH","3x3 BLD",
    "4x4 BLD","5x5 BLD","Pyraminx","Skewb","Square-1","Megaminx","Clock",
    "2-gen RU","2-gen LU","Cross","F2L","LS + LL","OLL + PLL","PLL only"};

static uint32_t rs = 2463534242u;
static int rnd(int n) {                      /* unbiased xorshift32 */
    uint32_t lim = 0xFFFFFFFFu - (0xFFFFFFFFu % (uint32_t)n);
    do { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; } while (rs >= lim);
    return rs % n;
}

/* ---------- cubie model ---------- */
typedef struct { uint8_t cp[8], co[8], ep[12], eo[12]; } Cube;
/* corners URF UFL ULB UBR DFR DLF DBL DRB; edges UR UF UL UB DR DF DL DB FR FL BL BR */
static const Cube BASE[6] = {
 {{3,0,1,2,4,5,6,7},{0},{3,0,1,2,4,5,6,7,8,9,10,11},{0}},                                  /* U */
 {{4,1,2,0,7,5,6,3},{2,0,0,1,1,0,0,2},{8,1,2,3,11,5,6,7,4,9,10,0},{0}},                    /* R */
 {{1,5,2,3,0,4,6,7},{1,2,0,0,2,1,0,0},{0,9,2,3,4,8,6,7,1,5,10,11},{0,1,0,0,0,1,0,0,1,1,0,0}}, /* F */
 {{0,1,2,3,5,6,7,4},{0},{0,1,2,3,5,6,7,4,8,9,10,11},{0}},                                  /* D */
 {{0,2,6,3,4,1,5,7},{0,1,2,0,0,2,1,0},{0,1,10,3,4,5,9,7,8,2,6,11},{0}},                    /* L */
 {{0,1,3,7,4,5,2,6},{0,0,1,2,0,0,2,1},{0,1,2,11,4,5,6,10,8,9,3,7},{0,0,0,1,0,0,0,1,0,0,1,1}}}; /* B */
static const Cube SOLVED = {{0,1,2,3,4,5,6,7},{0},{0,1,2,3,4,5,6,7,8,9,10,11},{0}};
static Cube MOVES[18];

static void mul(const Cube *a, const Cube *b, Cube *r) {
    Cube t;
    for (int i = 0; i < 8; i++) { t.cp[i] = a->cp[b->cp[i]]; t.co[i] = (a->co[b->cp[i]] + b->co[i]) % 3; }
    for (int i = 0; i < 12; i++) { t.ep[i] = a->ep[b->ep[i]]; t.eo[i] = (a->eo[b->ep[i]] + b->eo[i]) % 2; }
    *r = t;
}

/* ---------- coordinates ---------- */
static int perm_rank(const uint8_t *p, int n) {
    int r = 0;
    for (int i = 0; i < n; i++) { int s = 0; for (int j = i+1; j < n; j++) s += p[j] < p[i]; r = r*(n-i) + s; }
    return r;
}
static void perm_unrank(int r, uint8_t *p, int n, int base) {
    int code[12]; uint8_t left[12];
    for (int i = n-1; i >= 0; i--) { code[i] = r % (n-i); r /= (n-i); }
    for (int i = 0; i < n; i++) left[i] = base + i;
    for (int i = 0; i < n; i++) { p[i] = left[code[i]]; memmove(left+code[i], left+code[i]+1, n-i-1-code[i]); }
}
static int get_twist(const Cube *c){ int v=0; for(int i=0;i<7;i++) v=v*3+c->co[i]; return v; }
static void set_twist(Cube *c,int v){ int s=0; for(int i=6;i>=0;i--){c->co[i]=v%3; s+=v%3; v/=3;} c->co[7]=(3-s%3)%3; }
static int get_flip(const Cube *c){ int v=0; for(int i=0;i<11;i++) v=v*2+c->eo[i]; return v; }
static void set_flip(Cube *c,int v){ int s=0; for(int i=10;i>=0;i--){c->eo[i]=v&1; s+=v&1; v>>=1;} c->eo[11]=s&1; }
/* slice: which 4 positions hold the FR FL BL BR edges, as a 12-bit mask */
static int16_t slice_of_mask[4096]; static uint16_t mask_of_slice[495];
static int get_slice(const Cube *c){ int m=0; for(int i=0;i<12;i++) if(c->ep[i]>=8) m|=1<<i; return slice_of_mask[m]; }
static void set_slice(Cube *c,int v){ int m=mask_of_slice[v], a=8, b=0; for(int i=0;i<12;i++) c->ep[i]=(m>>i&1)?a++:b++; }
static int get_cperm(const Cube *c){ return perm_rank(c->cp,8); }
static void set_cperm(Cube *c,int v){ perm_unrank(v,c->cp,8,0); }
static int get_eperm(const Cube *c){ return perm_rank(c->ep,8); }
static void set_eperm(Cube *c,int v){ perm_unrank(v,c->ep,8,0); }
static int get_sperm(const Cube *c){ return perm_rank(c->ep+8,4); }
static void set_sperm(Cube *c,int v){ perm_unrank(v,c->ep+8,4,8); }

static uint16_t twist_mv[2187][18], flip_mv[2048][18], slice_mv[495][18];
static uint16_t cp_mv[40320][10], ep_mv[40320][10], sp_mv[24][10];
static uint8_t pr_st[495*2187], pr_sf[495*2048], pr_cp[40320*24], pr_ep[40320*24];
static const int P2MOVES[10] = {0,1,2,9,10,11,4,7,13,16}; /* U U2 U' D D2 D' R2 F2 L2 B2 */
static int solved_slice;

static void build_move(uint16_t *t, int size, int nm, const int *mv,
                       void (*set)(Cube*,int), int (*get)(const Cube*)) {
    for (int i = 0; i < size; i++) {
        Cube c = SOLVED, r; set(&c, i);
        for (int m = 0; m < nm; m++) { mul(&c, &MOVES[mv ? mv[m] : m], &r); t[i*nm+m] = get(&r); }
    }
}
/* BFS over the product of two coordinates */
static void build_prune(uint8_t *t, int na, int nb, int nm, const uint16_t *ma, const uint16_t *mb, int start) {
    int total = na*nb, done = 1;
    memset(t, 0xFF, total); t[start] = 0;
    for (int d = 0; done < total && d < 20; d++)
        for (int i = 0; i < total; i++) {
            if (t[i] != d) continue;
            int a = i / nb, b = i % nb;
            for (int m = 0; m < nm; m++) {
                int j = ma[a*nm+m]*nb + mb[b*nm+m];
                if (t[j] == 0xFF) { t[j] = d+1; done++; }
            }
        }
}

/* ---------- 2x2 (DBL corner fixed, moves U R F) ---------- */
static uint16_t p2_mv[5040][9], o2_mv[729][9];
static uint8_t p2_pr[5040], o2_pr[729];
static const int POS2[7] = {0,1,2,3,4,5,7};
static void two_to_cube(int p, int o, Cube *c) {
    uint8_t q[7]; perm_unrank(p, q, 7, 0);
    *c = SOLVED; int s = 0;
    for (int i = 0; i < 7; i++) c->cp[POS2[i]] = POS2[q[i]];
    for (int i = 0; i < 6; i++) { c->co[POS2[i]] = o % 3; s += o % 3; o /= 3; }
    c->co[POS2[6]] = (3 - s % 3) % 3;
}
static void cube_to_two(const Cube *c, int *p, int *o) {
    uint8_t q[7];
    for (int i = 0; i < 7; i++) q[i] = c->cp[POS2[i]] == 7 ? 6 : c->cp[POS2[i]];
    *p = perm_rank(q, 7); *o = 0;
    for (int i = 5; i >= 0; i--) *o = *o*3 + c->co[POS2[i]];
}
static void build_single(uint8_t *t, int n, const uint16_t *mv) {
    memset(t, 0xFF, n); t[0] = 0;
    for (int d = 0; d < 15; d++)
        for (int i = 0; i < n; i++) if (t[i] == d)
            for (int m = 0; m < 9; m++) if (t[mv[i*9+m]] == 0xFF) t[mv[i*9+m]] = d+1;
}

void scramble_init(uint32_t seed) {
    rs = seed ? seed : 1;
    for (int f = 0; f < 6; f++) {
        MOVES[f*3] = BASE[f];
        mul(&MOVES[f*3], &BASE[f], &MOVES[f*3+1]);
        mul(&MOVES[f*3+1], &BASE[f], &MOVES[f*3+2]);
    }
    int n = 0;
    for (int m = 0; m < 4096; m++) {
        slice_of_mask[m] = -1;
        if (__builtin_popcount(m) == 4) { slice_of_mask[m] = n; mask_of_slice[n++] = m; }
    }
    solved_slice = slice_of_mask[0xF00];
    build_move(&twist_mv[0][0],2187,18,NULL,set_twist,get_twist);
    build_move(&flip_mv[0][0],2048,18,NULL,set_flip,get_flip);
    build_move(&slice_mv[0][0],495,18,NULL,set_slice,get_slice);
    build_move(&cp_mv[0][0],40320,10,P2MOVES,set_cperm,get_cperm);
    build_move(&ep_mv[0][0],40320,10,P2MOVES,set_eperm,get_eperm);
    build_move(&sp_mv[0][0],24,10,P2MOVES,set_sperm,get_sperm);
    build_prune(pr_st,495,2187,18,&slice_mv[0][0],&twist_mv[0][0],solved_slice*2187);
    build_prune(pr_sf,495,2048,18,&slice_mv[0][0],&flip_mv[0][0],solved_slice*2048);
    build_prune(pr_cp,40320,24,10,&cp_mv[0][0],&sp_mv[0][0],0);
    build_prune(pr_ep,40320,24,10,&ep_mv[0][0],&sp_mv[0][0],0);
    for (int p = 0; p < 5040; p++) for (int m = 0; m < 9; m++) {
        Cube c, r; int a, b; two_to_cube(p, 0, &c); mul(&c, &MOVES[m], &r); cube_to_two(&r, &a, &b); p2_mv[p][m] = a; }
    for (int o = 0; o < 729; o++) for (int m = 0; m < 9; m++) {
        Cube c, r; int a, b; two_to_cube(0, o, &c); mul(&c, &MOVES[m], &r); cube_to_two(&r, &a, &b); o2_mv[o][m] = b; }
    build_single(p2_pr, 5040, &p2_mv[0][0]);
    build_single(o2_pr, 729, &o2_mv[0][0]);
}

/* ---------- two-phase search ---------- */
static int sol[40], sol_len;
static Cube start_cube;
static long nodes;

static int skip(int face, int last) { return last >= 0 && (face == last || face == last-3); }

static int phase2(int cp, int ep, int sp, int depth, int n, int last) {
    if (depth == 0) { if (!cp && !ep && !sp) { sol_len = n; return 1; } return 0; }
    if (pr_cp[cp*24+sp] > depth || pr_ep[ep*24+sp] > depth) return 0;
    for (int m = 0; m < 10; m++) {
        int face = P2MOVES[m] / 3;
        if (skip(face, last)) continue;
        sol[n] = P2MOVES[m];
        if (phase2(cp_mv[cp][m], ep_mv[ep][m], sp_mv[sp][m], depth-1, n+1, face)) return 1;
    }
    return 0;
}
static int phase1(int tw, int fl, int sl, int depth, int n, int last, int max_total) {
    if (depth == 0) {
        if (tw || fl || sl != solved_slice) return 0;
        if (n) { int m = sol[n-1], f = m/3; if (f == 0 || f == 3 || m%3 == 1) return 0; }
        Cube c = start_cube;
        for (int i = 0; i < n; i++) mul(&c, &MOVES[sol[i]], &c);
        int cp = get_cperm(&c), ep = get_eperm(&c), sp = get_sperm(&c);
        int lim = max_total - n; if (lim > 11) lim = 11;
        for (int d = 0; d <= lim; d++)
            if (phase2(cp, ep, sp, d, n, last)) return 1;
        return 0;
    }
    if (pr_st[sl*2187+tw] > depth || pr_sf[sl*2048+fl] > depth) return 0;
    if (++nodes > 3000000) return 0;
    for (int m = 0; m < 18; m++) {
        int face = m / 3;
        if (skip(face, last)) continue;
        sol[n] = m;
        if (phase1(twist_mv[tw][m], flip_mv[fl][m], slice_mv[sl][m], depth-1, n+1, face, max_total)) return 1;
    }
    return 0;
}
static int solve3(const Cube *c) {
    start_cube = *c;
    for (int max = 22; max <= 30; max++) {
        nodes = 0;
        for (int d = 0; d <= 12; d++)
            if (phase1(get_twist(c), get_flip(c), get_slice(c), d, 0, -1, max)) return 1;
    }
    return 0;
}
static int parity(const uint8_t *p, int n) { int s=0; for(int i=0;i<n;i++) for(int j=i+1;j<n;j++) s^=p[i]>p[j]; return s; }
static void random_cube(Cube *c) {
    *c = SOLVED;
    for (int i = 7; i > 0; i--) { int j = rnd(i+1); uint8_t t=c->cp[i]; c->cp[i]=c->cp[j]; c->cp[j]=t; }
    for (int i = 11; i > 0; i--) { int j = rnd(i+1); uint8_t t=c->ep[i]; c->ep[i]=c->ep[j]; c->ep[j]=t; }
    if (parity(c->cp,8) != parity(c->ep,12)) { uint8_t t=c->ep[0]; c->ep[0]=c->ep[1]; c->ep[1]=t; }
    set_twist(c, rnd(2187)); set_flip(c, rnd(2048));
}

static void add(char *out, const char *fmt, ...) __attribute__((format(printf,2,3)));
#include <stdarg.h>
static void add(char *out, const char *fmt, ...) {
    size_t n = strlen(out); va_list ap; va_start(ap, fmt);
    vsnprintf(out+n, SCRAMBLE_LEN-n, fmt, ap); va_end(ap);
}
static const char *SUF[3] = {"", "2", "'"};
/* the scramble is the inverse of the solution */
static void emit_inverse(char *out, const int *s, int n) {
    for (int i = n-1; i >= 0; i--) add(out, "%c%s ", "URFDLB"[s[i]/3], SUF[2 - s[i]%3]);
}
static void scr333(char *out) {
    Cube c;
    do { random_cube(&c); } while (!solve3(&c) || sol_len < 2);
    emit_inverse(out, sol, sol_len);
}
static int search2(int p, int o, int depth, int n, int last) {
    if (depth == 0) { if (!p && !o) { sol_len = n; return 1; } return 0; }
    if (p2_pr[p] > depth || o2_pr[o] > depth) return 0;
    for (int m = 0; m < 9; m++) {
        if (m/3 == last) continue;
        sol[n] = m;
        if (search2(p2_mv[p][m], o2_mv[o][m], depth-1, n+1, m/3)) return 1;
    }
    return 0;
}
static void scr222(char *out) {
    for (;;) {
        int p = rnd(5040), o = rnd(729), easy = 0;
        for (int d = 0; d < 4; d++) if (search2(p,o,d,0,-1)) { easy = 1; break; }
        if (easy) continue;                       /* WCA: at least 4 moves to solve */
        for (int d = 9; d <= 13; d++) if (search2(p,o,d,0,-1)) { emit_inverse(out, sol, sol_len); return; }
    }
}

/* ---------- random-move scrambles ---------- */
static void scr_big(char *out, int n, int len) {
    int last_axis = -1, used = 0;
    for (int i = 0; i < len; ) {
        int f = rnd(6), w = 1 + rnd(n/2), axis = f % 3;
        if (n % 2 == 0 && f >= 3 && w == n/2) continue;      /* same as opposite face */
        int bit = 1 << ((f/3)*3 + w - 1);
        if (axis == last_axis && (used & bit)) continue;
        if (axis != last_axis) used = 0;
        used |= bit; last_axis = axis;
        if (w > 2) add(out, "%d", w);
        add(out, "%c%s%s ", "URFDLB"[f], w > 1 ? "w" : "", SUF[rnd(3)]);
        i++;
    }
}
static void scr_small(char *out, const char *faces, int len) {
    int last = -1;
    for (int i = 0; i < len; i++) {
        int f; do f = rnd(4); while (f == last); last = f;
        add(out, "%c%s ", faces[f], rnd(2) ? "'" : "");
    }
}
static void scr_pyra(char *out) {
    scr_small(out, "ULRB", 10);
    for (int i = 0; i < 4; i++) { int t = rnd(3); if (t) add(out, "%c%s ", "ulrb"[i], t == 2 ? "'" : ""); }
}
static void scr_sq1(char *out) {
    /* 12 slots of 30 degrees per layer; value = piece id, corners fill two slots */
    int top[12] = {0,0,1,2,2,3,4,4,5,6,6,7}, bot[12] = {8,9,9,10,11,11,12,13,13,14,15,15};
    for (int i = 0; i < 12; i++) {
        int x, y, a[12], b[12];
        do {
            x = rnd(12); y = rnd(12);
            for (int k = 0; k < 12; k++) { a[(k+x)%12] = top[k]; b[(k+y)%12] = bot[k]; }
        } while ((!x && !y && i) || a[11]==a[0] || a[5]==a[6] || b[11]==b[0] || b[5]==b[6]);
        add(out, "(%d,%d)/ ", x > 6 ? x-12 : x, y > 6 ? y-12 : y);
        for (int k = 0; k < 6; k++) { int t = a[k]; a[k] = b[k]; b[k] = t; }
        memcpy(top, a, sizeof a); memcpy(bot, b, sizeof b);
    }
}
static void scr_mega(char *out) {
    for (int l = 0; l < 7; l++) {
        for (int i = 0; i < 10; i++) add(out, "%c%s ", i%2 ? 'D' : 'R', rnd(2) ? "++" : "--");
        add(out, "U%s\n", rnd(2) ? "'" : "");
    }
}
static void scr_clock(char *out) {
    static const char *P[14] = {"UR","DR","DL","UL","U","R","D","L","ALL","U","R","D","L","ALL"};
    for (int i = 0; i < 14; i++) {
        int v = rnd(12) - 5;
        if (i == 9) add(out, "y2 ");
        add(out, "%s%d%c ", P[i], abs(v), v < 0 ? '-' : '+');
    }
}

int event_cube_size(CubeEvent e) {
    switch (e) { case EV_222: return 2; case EV_333: case EV_OH: case EV_3BLD:
        case EV_RU: case EV_LU: case EV_CROSS: case EV_F2L: case EV_LSLL: case EV_LL: case EV_PLL: return 3;
        case EV_444: case EV_4BLD: return 4; case EV_555: case EV_5BLD: return 5;
        case EV_666: return 6; case EV_777: return 7; default: return 0; }
}

int event_yellow_top(CubeEvent e) { return e == EV_F2L || e == EV_LSLL || e == EV_LL || e == EV_PLL; }

/* <R,U> or <L,U>: the two faces alternate, so no turns ever cancel */
static void scr_2gen(char *out, char side) {
    int u = rnd(2);
    for (int i = 0; i < 25; i++, u ^= 1) add(out, "%c%s ", u ? 'U' : side, SUF[rnd(3)]);
}
static void scr_drill(CubeEvent ev, char *out);

void scramble_generate(CubeEvent ev, char *out) {
    out[0] = 0;
    switch (ev) {
        case EV_333: case EV_OH: case EV_CROSS: scr333(out); break;
        case EV_RU: scr_2gen(out, 'R'); break;
        case EV_LU: scr_2gen(out, 'L'); break;
        case EV_F2L: case EV_LSLL: case EV_LL: case EV_PLL: scr_drill(ev, out); break;
        case EV_222: scr222(out); break;
        case EV_444: scr_big(out, 4, 44); break;
        case EV_555: scr_big(out, 5, 60); break;
        case EV_666: scr_big(out, 6, 80); break;
        case EV_777: scr_big(out, 7, 100); break;
        case EV_3BLD: case EV_4BLD: case EV_5BLD: {
            if (ev == EV_3BLD) scr333(out); else scr_big(out, ev == EV_4BLD ? 4 : 5, ev == EV_4BLD ? 44 : 60);
            static const char *O1[6] = {"","x","x2","x'","z","z'"}, *O2[4] = {"","y","y2","y'"};
            int a = rnd(6), b = rnd(4);
            if (a) add(out, "%s ", O1[a]);
            if (b) add(out, "%s ", O2[b]);
            break;
        }
        case EV_PYRA: scr_pyra(out); break;
        case EV_SKEWB: scr_small(out, "RULB", 11); break;
        case EV_SQ1: scr_sq1(out); break;
        case EV_MEGA: scr_mega(out); break;
        case EV_CLOCK: scr_clock(out); break;
        default: break;
    }
    size_t n = strlen(out);
    while (n && (out[n-1] == ' ' || out[n-1] == '\n')) out[--n] = 0;
}

/* ---------- sticker model for the preview net (any NxN) ---------- */
typedef struct { int p[3]; int nrm[3]; uint8_t col; } Stk;
static const int NRM[6][3] = {{0,1,0},{1,0,0},{0,0,1},{0,-1,0},{-1,0,0},{0,0,-1}};
/* rotate a vector 90 degrees clockwise as seen from +axis */
static void rot(int *v, int axis) {
    int a = (axis+1)%3, b = (axis+2)%3, x = v[a], y = v[b];
    v[a] = y; v[b] = -x;
}
static void face_pos(int n, int f, int r, int c, int *p) {
    int u = 2*c-(n-1), v = 2*r-(n-1), e = n;
    switch (f) {
        case 0: p[0]=u;  p[1]=e;  p[2]=v;  break;
        case 1: p[0]=e;  p[1]=-v; p[2]=-u; break;
        case 2: p[0]=u;  p[1]=-v; p[2]=e;  break;
        case 3: p[0]=u;  p[1]=-e; p[2]=-v; break;
        case 4: p[0]=-e; p[1]=-v; p[2]=u;  break;
        default:p[0]=-u; p[1]=-v; p[2]=-e; break;
    }
}
void cube_net(int n, const char *s, uint8_t net[6][49]) {
    static Stk st[6*49]; int cnt = 0;
    for (int f = 0; f < 6; f++) for (int r = 0; r < n; r++) for (int c = 0; c < n; c++) {
        face_pos(n, f, r, c, st[cnt].p); memcpy(st[cnt].nrm, NRM[f], sizeof(int)*3); st[cnt++].col = f; }
    while (*s) {
        while (*s == ' ' || *s == '\n') s++;
        if (!*s) break;
        int w = 0; if (*s >= '2' && *s <= '9') w = *s++ - '0';
        char m = *s++; int wide = 0, turns = 1;
        if (*s == 'w') { wide = 1; s++; }
        if (*s == '2') { turns = 2; s++; } else if (*s == '\'') { turns = 3; s++; }
        const char *fp = strchr("URFDLB", m);
        int f = fp ? (int)(fp - "URFDLB") : m == 'x' ? 1 : m == 'y' ? 0 : m == 'z' ? 2 : -1;
        if (f < 0) continue;
        int layers = !fp ? n : wide ? (w ? w : 2) : 1;
        int axis = f % 3 == 0 ? 1 : f % 3 == 1 ? 0 : 2;
        int sign = f < 3 ? 1 : -1;
        if (sign < 0) turns = 4 - turns;           /* D L B turn the other way round the axis */
        for (int i = 0; i < cnt; i++) {
            if (st[i].p[axis]*sign < n - 2*layers) continue;
            for (int t = 0; t < turns; t++) { rot(st[i].p, axis); rot(st[i].nrm, axis); }
        }
    }
    for (int f = 0; f < 6; f++) for (int r = 0; r < n; r++) for (int c = 0; c < n; c++) {
        int p[3]; face_pos(n, f, r, c, p);
        for (int i = 0; i < cnt; i++) if (!memcmp(p, st[i].p, sizeof p)) { net[f][r*n+c] = st[i].col; break; }
    }
}

/* ---------- last-layer trainer ---------- */
static const char *const PLL_NAMES[PLL_COUNT] = {"Aa","Ab","E","F","Ga","Gb","Gc","Gd","H","Ja","Jb",
    "Na","Nb","Ra","Rb","T","Ua","Ub","V","Y","Z"};
static const char *const ALGS[CASE_COUNT] = {
    "x R' U R' D2 R U' R' D2 R2 x'", "x R2 D2 R U R' D2 R U' R x'",
    "x' R U' R' D R U R' D' R U R' D R U' R' D' x", "R' U' F' R U R' U' R' F R2 U' R' U' R U R' U R",
    "R2 U R' U R' U' R U' R2 U' D R' U R D'", "R' U' R U D' R2 U R' U R U' R U' R2 D",
    "R2 U' R U' R U R' U R2 U D' R U' R' D", "R U R' U' D R2 U' R U' R' U R' U R2 D'",
    "M2 U M2 U2 M2 U M2", "x R2 F R F' R U2 r' U r U2 x'", "R U R' F' R U R' U' R' F R2 U' R'",
    "R U R' U R U R' F' R U R' U' R' F R2 U' R' U2 R U' R'", "R' U R U' R' F' U' F R U R' F R' F' R U' R",
    "R U' R' U' R U R D R' U' R D' R' U2 R'", "R' U2 R U2 R' F R U R' U' R' F' R2",
    "R U R' U' R' F R2 U' R' U' R U R' F'", "M2 U M U2 M' U M2", "M2 U' M U2 M' U' M2",
    "R' U R' U' y R' F' R2 U' R' U R' F R F", "F R U' R' U' R U R' F' R U R' U' R' F R F'",
    "M' U M2 U M2 U M' U2 M2",
    /* OLL 1..57 */
    "R U2 R2 F R F' U2 R' F R F'", "F R U R' U' F' f R U R' U' f'", "f R U R' U' f' U' F R U R' U' F'",
    "f R U R' U' f' U F R U R' U' F'", "r' U2 R U R' U r", "r U2 R' U' R U' r'", "r U R' U R U2 r'",
    "r' U' R U' R' U2 r", "R U R' U' R' F R2 U R' U' F'", "R U R' U R' F R F' R U2 R'",
    "r U R' U R' F R F' R U2 r'", "F R U R' U' F' U F R U R' U' F'", "F U R U' R2 F' R U R U' R'",
    "R' F R U R' F' R F U' F'", "r' U' r R' U' R U r' U r", "r U r' R U R' U' r U' r'",
    "R U R' U R' F R F' U2 R' F R F'", "r U R' U R U2 r2 U' R U' R' U2 r", "r' R U R U R' U' r R2 F R F'",
    "r U R' U' M2 U R U' R' U' M'", "R U2 R' U' R U R' U' R U' R'", "R U2 R2 U' R2 U' R2 U2 R",
    "R2 D' R U2 R' D R U2 R", "r U R' U' r' F R F'", "F' r U R' U' r' F R", "R U2 R' U' R U' R'",
    "R U R' U R U2 R'", "r U R' U' r' R U R U' R'", "R U R' U' R U' R' F' U' F R U R'",
    "F R' F R2 U' R' U' R U R' F2", "R' U' F U R U' R' F' R", "L U F' U' L' U L F L'",
    "R U R' U' R' F R F'", "R U R2 U' R' F R U R U' F'", "R U2 R2 F R F' R U2 R'",
    "L' U' L U' L' U L U L F' L' F", "F R U' R' U' R U R' F'", "R U R' U R U' R' U' R' F R F'",
    "L F' L' U' L U F U' L'", "R' F R U R' U' F' U R", "R U R' U R U2 R' F R U R' U' F'",
    "R' U' R U' R' U2 R F R U R' U' F'", "F' U' L' U L F", "F U R U' R' F'", "F R U R' U' F'",
    "R' U' R' F R F' U R", "F' L' U' L U L' U' L U F", "F R U R' U' R U R' U' F'",
    "r U' r2 U r2 U r2 U' r", "r' U r2 U' r2 U' r2 U r'", "F U R U' R' U R U' R' F'",
    "R U R' U R U' B U' B' R'", "r' U' R U' R' U R U' R' U2 r", "r U R' U R U' R' U R U2 r'",
    "R U2 R2 U' R U' R' U2 F R F'", "r U r' U R U' R' U R U' R' r U' r'", "R U R' U' M' U R U' r'"};

const char *case_alg(int id) { return ALGS[id]; }
const char *case_name(int id) {
    static char names[CASE_COUNT][8];
    if (!names[id][0]) {
        if (id < PLL_COUNT) snprintf(names[id], 8, "%s", PLL_NAMES[id]);
        else snprintf(names[id], 8, "%d", id - PLL_COUNT + 1);
    }
    return names[id];
}

/* Rewrite an algorithm (wide, slice, rotation moves) as plain face turns. Returns the count. */
static int to_face_moves(const char *s, int *out) {
    int at[6] = {0,1,2,3,4,5};              /* absolute face now sitting at U R F D L B */
    int n = 0;
    while (*s) {
        if (*s == ' ') { s++; continue; }
        char m = *s++; int turns = 1;
        if (*s == '2') { turns = 2; s++; }
        if (*s == '\'') { turns = 4 - turns; s++; }
        /* each token = face quarter turns (face, amount) followed by a rotation */
        int f1 = -1, a1 = 0, f2 = -1, a2 = 0, axis = -1, ra = 0;
        const char *fp = strchr("URFDLB", m);
        if (fp) { f1 = fp - "URFDLB"; a1 = 1; }
        else switch (m) {
            case 'r': f1 = 4; a1 = 1; axis = 0; ra = 1; break;
            case 'l': f1 = 1; a1 = 1; axis = 0; ra = 3; break;
            case 'f': f1 = 5; a1 = 1; axis = 2; ra = 1; break;
            case 'M': f1 = 1; a1 = 1; f2 = 4; a2 = 3; axis = 0; ra = 3; break;
            case 'x': axis = 0; ra = 1; break;
            case 'y': axis = 1; ra = 1; break;
            case 'z': axis = 2; ra = 1; break;
        }
        for (int t = 0; t < turns; t++) {
            int fs[2] = {f1, f2}, as[2] = {a1, a2};
            for (int k = 0; k < 2; k++) if (fs[k] >= 0) {
                int face = at[fs[k]];
                if (n && out[n-1]/3 == face) {          /* merge with previous turn */
                    int q = (out[n-1]%3 + 1 + as[k]) % 4;
                    if (q) out[n-1] = face*3 + q-1; else n--;
                } else out[n++] = face*3 + as[k]-1;
            }
            for (int k = 0; k < ra; k++) {
                static const int CYC[3][4] = {{0,2,3,5},{2,1,5,4},{0,4,3,1}};
                const int *c = CYC[axis]; int first = at[c[0]];
                at[c[0]] = at[c[1]]; at[c[1]] = at[c[2]]; at[c[2]] = at[c[3]]; at[c[3]] = first;
            }
        }
    }
    return n;
}
void case_setup(int id, char *out) {
    int m[64], n = to_face_moves(ALGS[id], m);
    out[0] = 0;
    emit_inverse(out, m, n);
}
static void case_cube(int id, Cube *c) {
    int m[64], n = to_face_moves(ALGS[id], m);
    *c = SOLVED;
    for (int i = n-1; i >= 0; i--) mul(c, &MOVES[m[i]/3*3 + 2 - m[i]%3], c);
}
/* a random cube state belonging to the case */
static void case_state(int id, Cube *t) {
    Cube c; case_cube(id, &c);
    *t = SOLVED;
    int a = rnd(4), b = rnd(4);
    if (a) mul(t, &MOVES[a-1], t);
    mul(t, &c, t);
    if (b) mul(t, &MOVES[b-1], t);
    if (id >= PLL_COUNT) {                  /* OLL: any last-layer permutation */
        for (int i = 3; i > 0; i--) { int j = rnd(i+1); uint8_t x=t->cp[i]; t->cp[i]=t->cp[j]; t->cp[j]=x; }
        for (int i = 3; i > 0; i--) { int j = rnd(i+1); uint8_t x=t->ep[i]; t->ep[i]=t->ep[j]; t->ep[j]=x; }
        if (parity(t->cp,8) != parity(t->ep,12)) { uint8_t x=t->ep[0]; t->ep[0]=t->ep[1]; t->ep[1]=x; }
    }
}
static void scramble_for_state(const Cube *target, char *out) {
    /* random prefix, then solve what is left, so the same case never looks alike */
    int pre[3], full[64], n = 0, last = -1;
    Cube rest = SOLVED;
    for (int i = 0; i < 3; i++) {
        int f; do f = rnd(6); while (last >= 0 && f % 3 == last % 3);
        last = f; pre[i] = f*3 + rnd(3);
    }
    for (int i = 2; i >= 0; i--) mul(&rest, &MOVES[pre[i]/3*3 + 2 - pre[i]%3], &rest);
    mul(&rest, target, &rest);
    solve3(&rest);
    for (int i = 0; i < 3; i++) full[n++] = pre[i];
    for (int i = sol_len-1; i >= 0; i--) {
        int m = sol[i]/3*3 + 2 - sol[i]%3;
        if (n && full[n-1]/3 == m/3) {
            int q = (full[n-1]%3 + m%3 + 2) % 4;
            if (q) full[n-1] = m/3*3 + q-1; else n--;
        } else full[n++] = m;
    }
    out[0] = 0;
    for (int i = 0; i < n; i++) add(out, "%c%s ", "URFDLB"[full[i]/3], SUF[full[i]%3]);
    size_t len = strlen(out); if (len) out[len-1] = 0;
}
void trainer_scramble(int id, char *out) {
    Cube t; case_state(id, &t);
    scramble_for_state(&t, out);
}

/* ---------- CFOP drills: random state with the earlier steps already solved ---------- */
static void shuffle_at(uint8_t *p, const int *pos, int n) {
    for (int i = n-1; i > 0; i--) { int j = rnd(i+1); uint8_t t = p[pos[i]]; p[pos[i]] = p[pos[j]]; p[pos[j]] = t; }
}
static void scr_drill(CubeEvent ev, char *out) {
    /* positions still unsolved; cross is on D, the last slot is front-right */
    static const int C_ALL[8] = {0,1,2,3,4,5,6,7}, E_F2L[8] = {0,1,2,3,8,9,10,11};
    static const int C_LS[5] = {0,1,2,3,4}, E_LS[5] = {0,1,2,3,8};
    static const int LL[4] = {0,1,2,3};
    const int *cp = C_ALL, *ep = E_F2L; int nc = 8, ne = 8;
    if (ev == EV_LSLL) { cp = C_LS; ep = E_LS; nc = ne = 5; }
    else if (ev == EV_LL || ev == EV_PLL) { cp = ep = LL; nc = ne = 4; }
    Cube c;
    int done;
    do {
        c = SOLVED;
        shuffle_at(c.cp, cp, nc);
        shuffle_at(c.ep, ep, ne);
        if (parity(c.cp,8) != parity(c.ep,12)) { uint8_t t = c.ep[ep[0]]; c.ep[ep[0]] = c.ep[ep[1]]; c.ep[ep[1]] = t; }
        if (ev != EV_PLL) {
            int s = 0;
            for (int i = 0; i < nc-1; i++) { c.co[cp[i]] = rnd(3); s += c.co[cp[i]]; }
            c.co[cp[nc-1]] = (3 - s%3) % 3;
            s = 0;
            for (int i = 0; i < ne-1; i++) { c.eo[ep[i]] = rnd(2); s += c.eo[ep[i]]; }
            c.eo[ep[ne-1]] = s & 1;
        }
        /* reject states that are solved, or only a U turn from it */
        done = 0;
        for (int a = 0; a < 4; a++) {
            Cube t = c; if (a) mul(&c, &MOVES[a-1], &t);
            if (!memcmp(&t, &SOLVED, sizeof t)) done = 1;
        }
    } while (done);
    scramble_for_state(&c, out);
}
