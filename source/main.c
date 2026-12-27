#include <3ds.h>
#include <citro2d.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "data.h"

#define DIR_PATH "sdmc:/3ds/cubetimer"
#define SAVE_PATH DIR_PATH "/data.txt"

#define RGB(r,g,b) C2D_Color32(r,g,b,255)
#define C_BG    RGB(18,20,26)
#define C_PANEL RGB(36,40,52)
#define C_HI    RGB(64,104,190)
#define C_TEXT  RGB(236,238,242)
#define C_DIM   RGB(140,146,160)
#define C_GREEN RGB(70,210,100)
#define C_RED   RGB(235,75,75)
#define C_YELL  RGB(245,200,60)

typedef enum { TAB_TIMER, TAB_TRAIN, TAB_TIMES, TAB_STATS, TAB_SESS, TAB_SET, TAB_COUNT } Tab;
typedef enum { T_IDLE, T_ARM_INSPECT, T_INSPECT, T_HOLD, T_RUN, T_STOPPED } TState;
typedef enum { A_NONE, A_TAB, A_PLUS2, A_DNF, A_DEL, A_SCRAMBLE, A_ROW, A_BACK, A_UP, A_DOWN,
    A_SES, A_NEW, A_RENAME, A_EVENT, A_DELSES, A_CLEAR, A_EXPORT, A_INSP, A_HIDE, A_HOLDM, A_HOLDP,
    A_YES, A_NO,
    A_SET, A_ALL, A_NONE_SEL, A_CASE, A_PRACTICE, A_PICK, A_UNDO, A_SKIP, A_SUBSETS, A_EVBACK } Action;
typedef enum { ASK_NONE, ASK_DELSOLVE, ASK_DELSES, ASK_CLEAR } Ask;

static Data db;
static Tab tab = TAB_TIMER;
static TState ts = T_IDLE;
static Ask ask = ASK_NONE;
static int ask_index, detail = -1, times_top, ses_top, event_pick = -1;   /* event_pick: 0 new, 1 change */
static u64 t_start, t_insp, t_hold;
static bool from_inspect, quit_flag;
static int run_ms;
static char scramble[SCRAMBLE_LEN], toast[80];
static u64 toast_until;
static bool need_scramble = true;
static bool subsets;                   /* event chooser is on the 3x3 subsets page */

/* ---------- trainer state ---------- */
#define TRAIN_PATH DIR_PATH "/trainer.txt"
typedef struct { int sel, count, best; long long sum; } CaseStat;
static CaseStat tr[CASE_COUNT], undo_stat;
static bool picking = true;
static int pick_set, shown_case, train_case = -1, last_case = -1, last_ms, undo_case = -1;
static bool training(void) { return tab == TAB_TRAIN && !picking; }
static int selected_count(void) { int n = 0; for (int i = 0; i < CASE_COUNT; i++) n += tr[i].sel; return n; }
static int next_case(void) {
    int list[CASE_COUNT], n = 0;
    for (int i = 0; i < CASE_COUNT; i++) if (tr[i].sel && (i != last_case || selected_count() == 1)) list[n++] = i;
    return n ? list[rand() % n] : -1;
}

/* ---------- scramble worker ---------- */
static LightEvent w_go;
static int w_state;                 /* 0 idle, 1 working, 2 done */
static int w_quit;
static CubeEvent w_ev;
static int w_case = -1;             /* trainer case, or -1 for a normal scramble */
static char w_buf[SCRAMBLE_LEN];
static u32 w_seed;
static void worker(void *arg) {
    (void)arg;
    scramble_init(w_seed);
    for (;;) {
        LightEvent_Wait(&w_go);
        if (__atomic_load_n(&w_quit, __ATOMIC_ACQUIRE)) return;
        if (w_case >= 0) trainer_scramble(w_case, w_buf);
        else scramble_generate(w_ev, w_buf);
        __atomic_store_n(&w_state, 2, __ATOMIC_RELEASE);
    }
}
static Session *cur(void) { return &db.ses[db.set.current]; }
static void new_scramble(void) { need_scramble = true; scramble[0] = 0; }
static void pump_scramble(void) {
    static bool was;
    if (training() != was) { was = training(); new_scramble(); }
    int st = __atomic_load_n(&w_state, __ATOMIC_ACQUIRE);
    if (st == 2) {
        bool fits = training() ? w_case >= 0 && tr[w_case].sel : w_case < 0 && w_ev == cur()->ev;
        if (need_scramble && fits) { strcpy(scramble, w_buf); train_case = w_case; need_scramble = false; }
        w_state = st = 0;
    }
    if (st == 0 && need_scramble) {
        w_ev = cur()->ev;
        w_case = training() ? next_case() : -1;
        if (training() && w_case < 0) return;
        __atomic_store_n(&w_state, 1, __ATOMIC_RELEASE);
        LightEvent_Signal(&w_go);
    }
}

/* ---------- cached statistics ---------- */
static const int SIZES[6] = {1,3,5,12,50,100};
static const char *const SNAMES[6] = {"single","mo3","ao5","ao12","ao50","ao100"};
static int c_cur[6], c_best[6], c_mean, c_solved, c_sd, c_worst;
static bool dirty = true;
static void refresh_stats(void) {
    if (!dirty) return;
    Session *s = cur(); int e = s->n - 1;
    for (int i = 0; i < 6; i++) {
        int n = SIZES[i];
        c_cur[i] = s->n < n ? NO_STAT : n == 1 ? solve_value(&s->s[e]) : n == 3 ? stat_mean3(s, e) : stat_average(s, e, n);
        c_best[i] = stat_best_average(s, n);
    }
    c_mean = stat_session_mean(s, &c_solved, &c_sd);
    c_worst = stat_worst(s);
    dirty = false;
}
static void say(const char *m) { snprintf(toast, sizeof toast, "%s", m); toast_until = osGetTime() + 2500; }
static void changed(void) {
    dirty = true;
    if (!data_save(&db, SAVE_PATH)) say("SAVE FAILED - check the SD card");
}

static void save_trainer(void) {
    FILE *f = fopen(TRAIN_PATH ".tmp", "w");
    if (!f) { say("SAVE FAILED - check the SD card"); return; }
    for (int i = 0; i < CASE_COUNT; i++) fprintf(f, "%d %d %d %d %lld\n", i, tr[i].sel, tr[i].count, tr[i].best, tr[i].sum);
    if (fclose(f)) { say("SAVE FAILED - check the SD card"); return; }
    remove(TRAIN_PATH);
    rename(TRAIN_PATH ".tmp", TRAIN_PATH);
}
static void load_trainer(void) {
    FILE *f = fopen(TRAIN_PATH, "r");
    if (!f) f = fopen(TRAIN_PATH ".tmp", "r");
    if (!f) { for (int i = 0; i < PLL_COUNT; i++) tr[i].sel = 1; return; }
    int i, sel, count, best; long long sum;
    while (fscanf(f, "%d %d %d %d %lld", &i, &sel, &count, &best, &sum) == 5)
        if (i >= 0 && i < CASE_COUNT) tr[i] = (CaseStat){sel != 0, count, best, sum};
    fclose(f);
}

/* ---------- drawing ---------- */
static C2D_TextBuf tbuf;
static struct { float x, y, w, h; Action a; int arg; } hit[96];
static int nhit;

static float text_w(const char *s, float sc) {
    C2D_Text t; float w, h;
    C2D_TextParse(&t, tbuf, s); C2D_TextGetDimensions(&t, sc, sc, &w, &h);
    return w;
}
static void text(float x, float y, float sc, u32 col, const char *s) {
    C2D_Text t;
    C2D_TextParse(&t, tbuf, s); C2D_TextOptimize(&t);
    C2D_DrawText(&t, C2D_WithColor, x, y, 0.5f, sc, sc, col);
}
static void ctext(float cx, float y, float sc, u32 col, const char *s) { text(cx - text_w(s, sc)/2, y, sc, col, s); }
static void rect(float x, float y, float w, float h, u32 c) { C2D_DrawRectSolid(x, y, 0.4f, w, h, c); }
static void zone(float x, float y, float w, float h, Action a, int arg) {
    if (nhit < 96) { hit[nhit].x=x; hit[nhit].y=y; hit[nhit].w=w; hit[nhit].h=h; hit[nhit].a=a; hit[nhit].arg=arg; nhit++; }
}
static void button(float x, float y, float w, float h, const char *label, u32 bg, Action a, int arg) {
    rect(x, y, w, h, bg);
    float sc = 0.48f, tw = text_w(label, sc);
    if (tw > w-4) sc *= (w-4)/tw;
    ctext(x+w/2, y+h/2-15*sc, sc, C_TEXT, label);
    zone(x, y, w, h, a, arg);
}
static void ftime(int ms, char *o) { format_time(ms, o, 16); }

/* word wrap; returns number of lines, draws if draw is set */
static int wrap(const char *s, float y, float sc, float maxw, bool draw) {
    char line[200] = "", word[48], tryl[256];
    int lines = 0;
    float lh = 30*sc;
    while (*s) {
        int n = 0;
        while (*s == ' ') s++;
        while (*s && *s != ' ' && *s != '\n' && n < 47) word[n++] = *s++;
        word[n] = 0;
        bool nl = *s == '\n';
        if (nl) s++;
        snprintf(tryl, sizeof tryl, "%s%s%s", line, line[0] ? "  " : "", word);
        if (line[0] && (strlen(tryl) >= sizeof line || text_w(tryl, sc) > maxw)) {
            if (draw) ctext(200, y + lines*lh, sc, C_TEXT, line);
            lines++; strcpy(line, word);
        } else snprintf(line, sizeof line, "%s", tryl);
        if (nl || !*s) { if (draw) ctext(200, y + lines*lh, sc, C_TEXT, line); lines++; line[0] = 0; }
    }
    return lines;
}
static void draw_scramble(float y, float maxh) {
    if (need_scramble) { ctext(200, y+20, 0.55f, C_DIM, "Generating scramble..."); return; }
    float sc = 0.8f;
    while (sc > 0.3f && wrap(scramble, 0, sc, 388, false)*30*sc > maxh) sc -= 0.02f;
    wrap(scramble, y, sc, 388, true);
}
static void draw_net(float x, float y, float w) {
    int n = event_cube_size(cur()->ev);
    if (!n || need_scramble) return;
    static uint8_t net[6][49]; static char last[SCRAMBLE_LEN]; static int lastn;
    if (lastn != n || strcmp(last, scramble)) { cube_net(n, scramble, net); strcpy(last, scramble); lastn = n; }
    u32 col[6] = {RGB(255,255,255), RGB(220,40,40), RGB(40,180,70), RGB(255,220,30), RGB(255,140,20), RGB(40,90,230)};
    if (event_yellow_top(cur()->ev)) {             /* turn the cube over, green still in front */
        u32 t = col[0]; col[0] = col[3]; col[3] = t;
        t = col[1]; col[1] = col[4]; col[4] = t;
    }
    static const int at[6][2] = {{1,0},{2,1},{1,1},{1,2},{0,1},{3,1}};
    float fs = w/4, cell = (fs-2)/n;
    for (int f = 0; f < 6; f++) for (int r = 0; r < n; r++) for (int c = 0; c < n; c++)
        rect(x + at[f][0]*fs + c*cell, y + at[f][1]*fs + r*cell, cell-0.7f, cell-0.7f, col[net[f][r*n+c]]);
}
static void draw_graph(void) {
    Session *s = cur();
    ctext(200, 4, 0.55f, C_TEXT, s->name);
    int first = s->n > 100 ? s->n - 100 : 0, lo = 0x7FFFFFFF, hi = 0;
    for (int i = first; i < s->n; i++) { int v = solve_value(&s->s[i]); if (v >= 0) { if (v < lo) lo = v; if (v > hi) hi = v; } }
    if (hi == 0 && lo == 0x7FFFFFFF) { ctext(200, 110, 0.6f, C_DIM, "No times yet"); return; }
    if (hi == lo) hi = lo + 1000;
    char b[16];
    ftime(hi, b); text(4, 26, 0.4f, C_DIM, b);
    ftime(lo, b); text(4, 208, 0.4f, C_DIM, b);
    rect(50, 30, 1, 190, C_DIM); rect(50, 220, 342, 1, C_DIM);
    int cnt = s->n - first;
    float dx = cnt > 1 ? 336.0f/(cnt-1) : 0, px = -1, py = 0, ax = -1, ay = 0;
    for (int i = first; i < s->n; i++) {
        float x = 54 + dx*(i-first);
        int v = solve_value(&s->s[i]);
        if (v >= 0) {
            float y = 216 - 182.0f*(v-lo)/(hi-lo);
            if (px >= 0) C2D_DrawLine(px, py, C_HI, x, y, C_HI, 1, 0.45f);
            rect(x-1.5f, y-1.5f, 3, 3, C_TEXT); px = x; py = y;
        }
        int a = stat_average(s, i, 5);
        if (a >= 0) {
            float y = 216 - 182.0f*(a-lo)/(hi-lo);
            if (y < 30) y = 30;
            if (y > 220) y = 220;
            if (ax >= 0) C2D_DrawLine(ax, ay, C_YELL, x, y, C_YELL, 1.5f, 0.55f);
            ax = x; ay = y;
        }
    }
    text(56, 223, 0.4f, C_DIM, "last 100 solves");
    text(300, 223, 0.4f, C_YELL, "line: ao5");
}

static const char *set_name(int id) { return id < PLL_COUNT ? "PLL" : "OLL"; }
/* top face plus the upper sticker row of each side, seen from above (yellow top, green front) */
static void draw_case(int id, float x, float y, float cell) {
    char setup[200]; uint8_t net[6][49];
    case_setup(id, setup); cube_net(3, setup, net);
    const u32 col[6] = {RGB(255,220,30), RGB(255,140,20), RGB(40,180,70), RGB(255,255,255), RGB(220,40,40), RGB(40,90,230)};
    float side = cell*0.4f, ox = x + side + 2, oy = y + side + 2;
#define CLR(v) (id >= PLL_COUNT ? ((v) == 0 ? col[0] : RGB(80,84,96)) : col[v])
    for (int i = 0; i < 9; i++) rect(ox + (i%3)*cell, oy + (i/3)*cell, cell-1.5f, cell-1.5f, CLR(net[0][i]));
    for (int i = 0; i < 3; i++) {
        rect(ox + i*cell, y, cell-1.5f, side, CLR(net[5][2-i]));
        rect(ox + i*cell, oy + 3*cell + 0.5f, cell-1.5f, side, CLR(net[2][i]));
        rect(x, oy + i*cell, side, cell-1.5f, CLR(net[4][i]));
        rect(ox + 3*cell + 0.5f, oy + i*cell, side, cell-1.5f, CLR(net[1][2-i]));
    }
#undef CLR
}
static void case_line(int id, char *b, int len) {
    char m[16], best[16];
    if (!tr[id].count) { snprintf(b, len, "not practised yet"); return; }
    ftime((int)(tr[id].sum / tr[id].count), m); ftime(tr[id].best, best);
    snprintf(b, len, "%dx   mean %s   best %s", tr[id].count, m, best);
}
static void draw_top_train(void) {
    char b[96], t[16];
    if (picking) {
        int id = shown_case;
        snprintf(b, sizeof b, "%s %s", set_name(id), case_name(id)); ctext(200, 4, 0.7f, C_TEXT, b);
        draw_case(id, 148, 30, 27);
        float sc = 0.55f;
        while (sc > 0.3f && wrap(case_alg(id), 0, sc, 380, false) > 2) sc -= 0.02f;
        wrap(case_alg(id), 172, sc, 380, true);
        case_line(id, b, sizeof b); ctext(200, 214, 0.45f, C_DIM, b);
        return;
    }
    ctext(200, 3, 0.45f, C_DIM, "Trainer  -  hold yellow on top, green in front");
    if (!selected_count()) ctext(200, 50, 0.6f, C_TEXT, "Choose some cases first");
    else draw_scramble(22, 108);
    u32 col = C_TEXT;
    if (ts == T_HOLD) col = (svcGetSystemTick()-t_hold)/CPU_TICKS_PER_MSEC >= db.set.hold_ms ? C_GREEN : C_RED;
    ftime(ts == T_HOLD || last_case < 0 ? 0 : last_ms, t);
    ctext(200, 134, 2.2f, col, t);
    if (last_case >= 0) { snprintf(b, sizeof b, "that was %s %s", set_name(last_case), case_name(last_case)); ctext(200, 212, 0.6f, C_TEXT, b); }
}
static void draw_bottom_train(void) {
    char b[96];
    if (picking) {
        button(4, 27, 54, 22, "PLL", pick_set == 0 ? C_HI : C_PANEL, A_SET, 0);
        button(61, 27, 54, 22, "OLL", pick_set == 1 ? C_HI : C_PANEL, A_SET, 1);
        button(122, 27, 42, 22, "All", C_PANEL, A_ALL, 0);
        button(167, 27, 46, 22, "None", C_PANEL, A_NONE_SEL, 0);
        snprintf(b, sizeof b, "Practise (%d)", selected_count());
        button(220, 27, 96, 22, b, C_GREEN & 0xFFA0A0A0, A_PRACTICE, 0);
        int first = pick_set ? PLL_COUNT : 0, n = pick_set ? OLL_COUNT : PLL_COUNT;
        int cols = pick_set ? 10 : 7; float w = 320.0f/cols, h = pick_set ? 29 : 42;
        for (int i = 0; i < n; i++)
            button((i%cols)*w + 1, 54 + (i/cols)*h, w-2, h-2, case_name(first+i), tr[first+i].sel ? C_HI : C_PANEL, A_CASE, first+i);
        if (!pick_set) ctext(160, 196, 0.42f, C_DIM, "Tap a case to add or remove it");
        return;
    }
    if (last_case >= 0) {
        draw_case(last_case, 8, 40, 24);
        snprintf(b, sizeof b, "%s %s", set_name(last_case), case_name(last_case)); text(110, 34, 0.7f, C_TEXT, b);
        C2D_ViewTranslate(14, 0);
        float sc = 0.48f;
        while (sc > 0.3f && wrap(case_alg(last_case), 0, sc, 190, false)*30*sc > 70) sc -= 0.02f;
        wrap(case_alg(last_case), 62, sc, 190, true);
        C2D_ViewTranslate(-14, 0);
        case_line(last_case, b, sizeof b); ctext(160, 140, 0.42f, C_DIM, b);
    } else ctext(160, 85, 0.55f, C_DIM, "Hold here, A, or L+R to start");
    button(4, 164, 154, 32, "Choose cases", C_HI, A_PICK, 0);
    button(162, 164, 154, 32, "Undo last  (B)", C_PANEL, A_UNDO, 0);
    button(60, 202, 200, 22, "Skip case  (SELECT)", C_PANEL, A_SKIP, 0);
}

static void draw_top(void) {
    char b[64], t[16];
    Session *s = cur();
    if (ts == T_RUN) {
        if (db.set.hide_time) ctext(200, 85, 1.8f, C_TEXT, "SOLVING");
        else { int ms = (int)((svcGetSystemTick() - t_start) / CPU_TICKS_PER_MSEC); ftime(ms, t); ctext(200, 75, 2.6f, C_TEXT, t); }
        return;
    }
    if (ts == T_INSPECT || (ts == T_HOLD && from_inspect)) {
        int el = (int)((svcGetSystemTick() - t_insp) / CPU_TICKS_PER_MSEC);
        u32 col = C_TEXT;
        if (el >= 8000) col = C_YELL;
        if (el >= 12000) col = C_RED;
        if (ts == T_HOLD) col = (svcGetSystemTick()-t_hold)/CPU_TICKS_PER_MSEC >= db.set.hold_ms ? C_GREEN : C_RED;
        if (el > 17000) snprintf(b, sizeof b, "DNF");
        else if (el > 15000) snprintf(b, sizeof b, "+2");
        else snprintf(b, sizeof b, "%d", 15 - el/1000);
        ctext(200, 70, 3.0f, col, b);
        ctext(200, 180, 0.55f, C_DIM, el >= 12000 ? "12 seconds!" : el >= 8000 ? "8 seconds!" : "Inspection  (B cancels)");
        return;
    }
    if (tab == TAB_STATS) { draw_graph(); return; }
    if (tab == TAB_TRAIN) { draw_top_train(); return; }
    if (!strcmp(s->name, EVENT_NAMES[s->ev])) snprintf(b, sizeof b, "%s", s->name);
    else snprintf(b, sizeof b, "%s  -  %s", s->name, EVENT_NAMES[s->ev]);
    if (event_yellow_top(s->ev)) snprintf(b, sizeof b, "%s  -  hold yellow on top, green in front", EVENT_NAMES[s->ev]);
    ctext(200, 3, 0.45f, C_DIM, b);
    draw_scramble(22, 108);
    u32 col = C_TEXT;
    if (ts == T_HOLD) col = (svcGetSystemTick()-t_hold)/CPU_TICKS_PER_MSEC >= db.set.hold_ms ? C_GREEN : C_RED;
    if (ts == T_ARM_INSPECT) col = C_GREEN;
    if (s->n) {
        Solve *l = &s->s[s->n-1];
        ftime(solve_value(l), t);
        if (l->pen == PEN_PLUS2) strcat(t, "+");
    } else strcpy(t, "0.00");
    if (ts == T_HOLD) strcpy(t, "0.00");
    ctext(200, 134, 2.2f, col, t);
    refresh_stats();
    char a[16], c[16];
    ftime(c_cur[2], a); ftime(c_cur[3], c);
    snprintf(b, sizeof b, "ao5: %s     ao12: %s", a, c);
    ctext(200, 212, 0.6f, C_TEXT, b);
}

static void draw_tabs(void) {
    static const char *const N[TAB_COUNT] = {"Timer","Train","Times","Stats","Sessions","Setup"};
    for (int i = 0; i < TAB_COUNT; i++) button(i*53.4f, 0, 52, 24, N[i], i == tab ? C_HI : C_PANEL, A_TAB, i);
}
static void draw_bottom(void) {
    char b[96], t[16], u[16];
    Session *s = cur();
    refresh_stats();
    if (ts != T_IDLE) {
        ctext(160, 105, 0.6f, C_DIM, ts == T_RUN ? "Press any button or touch to stop" : "Release to start");
        return;
    }
    if (ask != ASK_NONE) {
        ctext(160, 60, 0.6f, C_TEXT, ask == ASK_DELSOLVE ? "Delete this solve?" :
              ask == ASK_DELSES ? "Delete this whole session?" : "Delete all times in this session?");
        ctext(160, 85, 0.45f, C_DIM, "A = yes    B = no");
        button(40, 130, 110, 44, "Yes", C_RED, A_YES, 0);
        button(170, 130, 110, 44, "No", C_PANEL, A_NO, 0);
        return;
    }
    if (event_pick >= 0) {
        ctext(160, 4, 0.55f, C_TEXT, subsets ? "3x3 subsets and drills" : "Choose an event");
        if (subsets) {
            static const char *const HINT[EV_COUNT - EV_RU] = {"R and U only", "L and U only",
                "full scramble", "cross done", "last pair + LL", "F2L done", "OLL done"};
            for (int i = EV_RU; i < EV_COUNT; i++) {
                int k = i - EV_RU; float x = 5 + (k%2)*158, y = 28 + (k/2)*45;
                rect(x, y, 152, 40, C_PANEL);
                ctext(x+76, y+3, 0.55f, C_TEXT, EVENT_NAMES[i]);
                ctext(x+76, y+22, 0.4f, C_DIM, HINT[k]);
                zone(x, y, 152, 40, A_EVENT, i);
            }
            button(5, 211, 100, 27, "Back", C_HI, A_EVBACK, 0);
        } else {
            for (int i = 0; i < EV_RU; i++)
                button(5 + (i%3)*105, 26 + (i/3)*35, 100, 31, EVENT_NAMES[i], C_PANEL, A_EVENT, i);
            button(5, 211, 205, 27, "3x3 subsets  >", C_HI, A_SUBSETS, 0);
        }
        button(215, 211, 100, 27, "Cancel", C_RED, A_BACK, 0);
        return;
    }
    draw_tabs();
    if (tab == TAB_TRAIN) draw_bottom_train();
    else if (tab == TAB_TIMER) {
        text(6, 30, 0.45f, C_DIM, "now"); text(58, 30, 0.45f, C_DIM, ""); text(96, 30, 0.45f, C_DIM, "best");
        for (int i = 0; i < 4; i++) {
            ftime(c_cur[i], t); ftime(c_best[i], u);
            text(6, 48+i*22, 0.45f, C_DIM, SNAMES[i]);
            text(56, 48+i*22, 0.5f, C_TEXT, t);
            text(112, 48+i*22, 0.5f, C_GREEN, u);
        }
        snprintf(b, sizeof b, "solves: %d/%d", c_solved, s->n);
        text(6, 140, 0.45f, C_DIM, b);
        draw_net(166, 40, 148);
        u8 pen = s->n ? s->s[s->n-1].pen : PEN_OK;
        button(4, 164, 100, 32, "+2  (X)", pen == PEN_PLUS2 ? C_YELL : C_PANEL, A_PLUS2, s->n-1);
        button(110, 164, 100, 32, "DNF  (Y)", pen == PEN_DNF ? C_RED : C_PANEL, A_DNF, s->n-1);
        button(216, 164, 100, 32, "Delete  (B)", C_PANEL, A_DEL, s->n-1);
        button(60, 202, 200, 22, "New scramble  (SELECT)", C_PANEL, A_SCRAMBLE, 0);
        ctext(160, 226, 0.38f, C_DIM, "Hold A, L+R or touch above. START quits.");
    } else if (tab == TAB_TIMES && detail >= 0 && detail < s->n) {
        Solve *v = &s->s[detail];
        ftime(solve_value(v), t);
        snprintf(b, sizeof b, "#%d    %s%s", detail+1, t, v->pen == PEN_PLUS2 ? "+" : "");
        ctext(160, 30, 0.8f, C_TEXT, b);
        time_t w = (time_t)v->when; struct tm *tm = gmtime(&w);
        if (tm) { strftime(b, sizeof b, "%Y-%m-%d  %H:%M", tm); ctext(160, 56, 0.45f, C_DIM, b); }
        ftime(stat_average(s, detail, 5), t); ftime(stat_average(s, detail, 12), u);
        snprintf(b, sizeof b, "ao5 %s    ao12 %s", t, u);
        ctext(160, 72, 0.45f, C_DIM, b);
        float sc = 0.55f;
        while (sc > 0.28f && wrap(v->scramble, 0, sc, 310, false)*30*sc > 100) sc -= 0.02f;
        /* wrap() centres on x=200, the bottom screen centre is 160 */
        C2D_ViewTranslate(-40, 0); wrap(v->scramble, 92, sc, 310, true); C2D_ViewTranslate(40, 0);
        button(4, 204, 75, 32, "+2", v->pen == PEN_PLUS2 ? C_YELL : C_PANEL, A_PLUS2, detail);
        button(83, 204, 75, 32, "DNF", v->pen == PEN_DNF ? C_RED : C_PANEL, A_DNF, detail);
        button(162, 204, 75, 32, "Delete", C_PANEL, A_DEL, detail);
        button(241, 204, 75, 32, "Back", C_HI, A_BACK, 0);
    } else if (tab == TAB_TIMES) {
        text(10, 28, 0.42f, C_DIM, "#"); text(60, 28, 0.42f, C_DIM, "time");
        text(140, 28, 0.42f, C_DIM, "ao5"); text(220, 28, 0.42f, C_DIM, "ao12");
        if (times_top > s->n - 8) times_top = s->n - 8;
        if (times_top < 0) times_top = 0;
        for (int row = 0; row < 8; row++) {
            int i = s->n - 1 - times_top - row;      /* newest first */
            if (i < 0) break;
            float y = 44 + row*20;
            rect(4, y, 280, 19, C_PANEL);
            snprintf(b, sizeof b, "%d", i+1); text(10, y+2, 0.45f, C_DIM, b);
            ftime(solve_value(&s->s[i]), t); if (s->s[i].pen == PEN_PLUS2) strcat(t, "+");
            text(60, y+2, 0.48f, C_TEXT, t);
            ftime(stat_average(s, i, 5), t); text(140, y+2, 0.45f, C_TEXT, t);
            ftime(stat_average(s, i, 12), t); text(220, y+2, 0.45f, C_TEXT, t);
            zone(4, y, 280, 19, A_ROW, i);
        }
        button(288, 44, 28, 78, "Up", C_PANEL, A_UP, 0);
        button(288, 125, 28, 78, "Dn", C_PANEL, A_DOWN, 0);
        ctext(160, 214, 0.4f, C_DIM, s->n ? "Tap a solve for details. Up/Down scrolls." : "No solves yet");
    } else if (tab == TAB_STATS) {
        text(90, 28, 0.45f, C_DIM, "current"); text(200, 28, 0.45f, C_DIM, "best");
        for (int i = 0; i < 6; i++) {
            float y = 45 + i*21;
            ftime(c_cur[i], t); ftime(c_best[i], u);
            text(12, y, 0.5f, C_DIM, SNAMES[i]); text(90, y, 0.55f, C_TEXT, t); text(200, y, 0.55f, C_GREEN, u);
        }
        ftime(c_mean, t); ftime(c_sd, u);
        snprintf(b, sizeof b, "solves %d/%d    mean %s", c_solved, s->n, t); text(12, 180, 0.5f, C_TEXT, b);
        ftime(c_worst, t);
        snprintf(b, sizeof b, "std dev %s    worst %s", u, t); text(12, 200, 0.5f, C_TEXT, b);
    } else if (tab == TAB_SESS) {
        if (ses_top > db.count - 5) ses_top = db.count - 5;
        if (ses_top < 0) ses_top = 0;
        for (int row = 0; row < 5 && ses_top+row < db.count; row++) {
            int i = ses_top + row; float y = 28 + row*24;
            rect(4, y, 280, 23, i == db.set.current ? C_HI : C_PANEL);
            text(10, y+4, 0.48f, C_TEXT, db.ses[i].name);
            snprintf(b, sizeof b, "%s (%d)", EVENT_NAMES[db.ses[i].ev], db.ses[i].n);
            text(276 - text_w(b, 0.42f), y+5, 0.42f, C_TEXT, b);
            zone(4, y, 280, 23, A_SES, i);
        }
        button(288, 28, 28, 58, "Up", C_PANEL, A_UP, 0);
        button(288, 89, 28, 58, "Dn", C_PANEL, A_DOWN, 0);
        button(4, 154, 100, 32, "New", C_HI, A_NEW, 0);
        button(110, 154, 100, 32, "Rename", C_PANEL, A_RENAME, 0);
        button(216, 154, 100, 32, "Change event", C_PANEL, A_EVENT, -1);
        button(4, 192, 100, 32, "Export CSV", C_PANEL, A_EXPORT, 0);
        button(110, 192, 100, 32, "Clear times", C_PANEL, A_CLEAR, 0);
        button(216, 192, 100, 32, "Delete", C_RED, A_DELSES, 0);
    } else {
        button(20, 40, 280, 34, db.set.inspection ? "15s inspection: ON" : "15s inspection: OFF",
               db.set.inspection ? C_HI : C_PANEL, A_INSP, 0);
        button(20, 82, 280, 34, db.set.hide_time ? "Hide time while solving: ON" : "Hide time while solving: OFF",
               db.set.hide_time ? C_HI : C_PANEL, A_HIDE, 0);
        snprintf(b, sizeof b, "Hold to start: %d.%02d s", db.set.hold_ms/1000, db.set.hold_ms%1000/10);
        ctext(160, 138, 0.55f, C_TEXT, b);
        button(20, 130, 50, 34, "-", C_PANEL, A_HOLDM, 0);
        button(250, 130, 50, 34, "+", C_PANEL, A_HOLDP, 0);
        ctext(160, 196, 0.42f, C_DIM, "Data is saved in /3ds/cubetimer/ on the SD card");
    }
}

/* ---------- actions ---------- */
static bool keyboard(const char *hint, const char *init, char *out) {
    SwkbdState kb;
    swkbdInit(&kb, SWKBD_TYPE_NORMAL, 2, NAME_LEN-1);
    swkbdSetHintText(&kb, hint);
    swkbdSetInitialText(&kb, init);
    swkbdSetValidation(&kb, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
    return swkbdInputText(&kb, out, NAME_LEN) == SWKBD_BUTTON_CONFIRM;
}
static void switch_session(int i) {
    db.set.current = i; detail = -1; times_top = 0; new_scramble(); changed();
}
static void do_action(Action a, int arg) {
    Session *s = cur();
    switch (a) {
    case A_TAB: tab = arg; detail = -1; break;
    case A_PLUS2: case A_DNF: {
        if (arg < 0 || arg >= s->n) break;
        u8 p = a == A_PLUS2 ? PEN_PLUS2 : PEN_DNF;
        s->s[arg].pen = s->s[arg].pen == p ? PEN_OK : p; changed(); break;
    }
    case A_DEL: if (arg >= 0 && arg < s->n) { ask = ASK_DELSOLVE; ask_index = arg; } break;
    case A_SCRAMBLE: new_scramble(); break;
    case A_ROW: detail = arg; break;
    case A_BACK: detail = -1; event_pick = -1; break;
    case A_UP: if (tab == TAB_TIMES) times_top -= 7; else ses_top -= 4; break;
    case A_DOWN: if (tab == TAB_TIMES) times_top += 7; else ses_top += 4; break;
    case A_SES: if (arg != db.set.current) switch_session(arg); break;
    case A_NEW: subsets = false; if (db.count < MAX_SESSIONS) event_pick = 0; else say("Session limit reached"); break;
    case A_EVENT:
        if (arg < 0) {                         /* "Change event" button */
            if (s->n) say("Make a new session: this one has times");
            else { event_pick = 1; subsets = false; }
        } else if (event_pick == 0) {
            char name[NAME_LEN];
            event_pick = -1;
            if (keyboard("Session name", EVENT_NAMES[arg], name) && data_add_session(&db, name, (CubeEvent)arg))
                switch_session(db.count-1);
        } else { s->ev = (CubeEvent)arg; event_pick = -1; new_scramble(); changed(); }
        break;
    case A_SUBSETS: subsets = true; break;
    case A_EVBACK: subsets = false; break;
    case A_RENAME: {
        char name[NAME_LEN];
        if (keyboard("Session name", s->name, name)) { snprintf(s->name, NAME_LEN, "%s", name); changed(); }
        break;
    }
    case A_DELSES: if (db.count > 1) ask = ASK_DELSES; else say("You need at least one session"); break;
    case A_CLEAR: if (s->n) ask = ASK_CLEAR; break;
    case A_EXPORT: {
        char path[96], msg[80];
        snprintf(path, sizeof path, DIR_PATH "/session%d.csv", db.set.current+1);
        if (data_export_csv(s, path)) { snprintf(msg, sizeof msg, "Saved session%d.csv", db.set.current+1); say(msg); }
        else say("Export failed");
        break;
    }
    case A_INSP: db.set.inspection = !db.set.inspection; changed(); break;
    case A_HIDE: db.set.hide_time = !db.set.hide_time; changed(); break;
    case A_HOLDM: if (db.set.hold_ms > 0) db.set.hold_ms -= 50; changed(); break;
    case A_HOLDP: if (db.set.hold_ms < 1000) db.set.hold_ms += 50; changed(); break;
    case A_YES:
        if (ask == ASK_DELSOLVE) { data_delete_solve(s, ask_index); detail = -1; changed(); }
        else if (ask == ASK_CLEAR) { data_clear_session(s); detail = -1; changed(); }
        else if (ask == ASK_DELSES) { data_delete_session(&db, db.set.current); detail = -1; times_top = 0; new_scramble(); changed(); }
        ask = ASK_NONE; break;
    case A_NO: ask = ASK_NONE; break;
    case A_SET: pick_set = arg; shown_case = arg ? PLL_COUNT : 0; break;
    case A_ALL: case A_NONE_SEL:
        for (int i = pick_set ? PLL_COUNT : 0; i < (pick_set ? CASE_COUNT : PLL_COUNT); i++) tr[i].sel = a == A_ALL;
        save_trainer(); break;
    case A_CASE: tr[arg].sel = !tr[arg].sel; shown_case = arg; save_trainer(); break;
    case A_PRACTICE: if (selected_count()) { picking = false; last_case = undo_case = -1; new_scramble(); } else say("Choose at least one case"); break;
    case A_PICK: picking = true; break;
    case A_UNDO:
        if (undo_case >= 0) { undo_stat.sel = tr[undo_case].sel; tr[undo_case] = undo_stat; undo_case = last_case = -1; save_trainer(); say("Last attempt removed"); }
        break;
    case A_SKIP: new_scramble(); break;
    default: break;
    }
}

/* ---------- timer and input ---------- */
static bool start_held(u32 held) { return (held & (KEY_A|KEY_TOUCH)) || ((held & KEY_L) && (held & KEY_R)); }
static void begin_start(u64 now) {
    from_inspect = db.set.inspection && !training();
    if (from_inspect) ts = T_ARM_INSPECT;
    else { ts = T_HOLD; t_hold = now; }
}

static void update(void) {
    hidScanInput();
    u32 down = hidKeysDown(), held = hidKeysHeld(), rep = hidKeysDownRepeat();
    u64 now = svcGetSystemTick();
    switch (ts) {
    case T_RUN:
        if (down & ~(u32)(KEY_CPAD_UP|KEY_CPAD_DOWN|KEY_CPAD_LEFT|KEY_CPAD_RIGHT|
                             KEY_CSTICK_UP|KEY_CSTICK_DOWN|KEY_CSTICK_LEFT|KEY_CSTICK_RIGHT)) {
            run_ms = (int)((now - t_start) / CPU_TICKS_PER_MSEC);
            Penalty p = PEN_OK;
            if (from_inspect) {
                int el = (int)((t_start - t_insp) / CPU_TICKS_PER_MSEC);
                p = el > 17000 ? PEN_DNF : el > 15000 ? PEN_PLUS2 : PEN_OK;
            }
            ts = T_STOPPED;
            if (training()) {
                CaseStat *c = &tr[train_case];
                undo_case = last_case = train_case; undo_stat = *c; last_ms = run_ms;
                if (!c->count || run_ms < c->best) c->best = run_ms;
                c->count++; c->sum += run_ms;
                new_scramble(); save_trainer();
                return;
            }
            if (!data_add_solve(cur(), run_ms, p, (int64_t)(osGetTime()/1000) - 2208988800LL, scramble))
                say("Out of memory: time not stored");
            times_top = 0; new_scramble(); changed();
        }
        return;
    case T_STOPPED:                      /* wait until everything is released */
        if (!(held & (KEY_A|KEY_B|KEY_X|KEY_Y|KEY_L|KEY_R|KEY_TOUCH|KEY_START|KEY_SELECT))) ts = T_IDLE;
        return;
    case T_ARM_INSPECT:
        if (!start_held(held)) { ts = T_INSPECT; t_insp = now; }
        return;
    case T_INSPECT:
        if (down & KEY_B) ts = T_IDLE;
        else if (start_held(held) && !need_scramble) { ts = T_HOLD; t_hold = now; }
        return;
    case T_HOLD:
        if (down & KEY_B) { ts = T_IDLE; return; }
        if (!start_held(held)) {
            if ((now - t_hold) / CPU_TICKS_PER_MSEC >= db.set.hold_ms) { ts = T_RUN; t_start = now; }
            else ts = from_inspect ? T_INSPECT : T_IDLE;
        }
        return;
    case T_IDLE: break;
    }
    if (down & KEY_START) { quit_flag = true; return; }
    if (ask != ASK_NONE) {
        if (down & KEY_A) { do_action(A_YES, 0); ts = T_STOPPED; return; }
        if (down & KEY_B) { do_action(A_NO, 0); return; }
    }
    if (down & KEY_TOUCH) {
        touchPosition tp; hidTouchRead(&tp);
        for (int i = 0; i < nhit; i++)
            if (tp.px >= hit[i].x && tp.px < hit[i].x+hit[i].w && tp.py >= hit[i].y && tp.py < hit[i].y+hit[i].h) {
                do_action(hit[i].a, hit[i].arg);
                nhit = 0;               /* the screen changes; wait for a redraw */
                return;
            }
        /* touching the panel between the tabs and the buttons starts the timer */
        if (nhit && ask == ASK_NONE && event_pick < 0 && (tab == TAB_TIMER || training()) && !need_scramble
            && tp.py >= 26 && tp.py < 162) begin_start(now);
        return;
    }
    if (ask != ASK_NONE) return;
    if (event_pick >= 0) { if (down & KEY_B) { if (subsets) subsets = false; else event_pick = -1; } return; }
    if (down & KEY_DRIGHT) { tab = (tab+1) % TAB_COUNT; detail = -1; }
    if (down & KEY_DLEFT)  { tab = (tab+TAB_COUNT-1) % TAB_COUNT; detail = -1; }
    if (training()) {
        if (down & KEY_B) do_action(A_UNDO, 0);
        if (down & KEY_SELECT) do_action(A_SKIP, 0);
        if (!need_scramble && (down & (KEY_A|KEY_L|KEY_R)) && start_held(held)) begin_start(now);
    } else if (tab == TAB_TIMES) {
        if (rep & KEY_DDOWN) times_top++;
        if (rep & KEY_DUP) times_top--;
        if (down & KEY_B) detail = -1;
    } else if (tab == TAB_SESS) {
        if ((rep & KEY_DDOWN) && db.set.current < db.count-1) { switch_session(db.set.current+1); if (db.set.current >= ses_top+5) ses_top++; }
        if ((rep & KEY_DUP) && db.set.current > 0) { switch_session(db.set.current-1); if (db.set.current < ses_top) ses_top--; }
    } else if (tab == TAB_TIMER) {
        int last = cur()->n - 1;
        if (down & KEY_X) do_action(A_PLUS2, last);
        if (down & KEY_Y) do_action(A_DNF, last);
        if (down & KEY_B) do_action(A_DEL, last);
        if (down & KEY_SELECT) new_scramble();
        if (ask == ASK_NONE && !need_scramble && (down & (KEY_A|KEY_L|KEY_R)) && start_held(held)) {
            begin_start(now);
        }
    }
}

int main(void) {
    gfxInitDefault();
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
    C2D_Init(C2D_DEFAULT_MAX_OBJECTS * 2);
    C2D_Prepare();
    C3D_RenderTarget *top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    C3D_RenderTarget *bot = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    tbuf = C2D_TextBufNew(8192);
    hidSetRepeatParameters(20, 4);

    mkdir("sdmc:/3ds", 0777);
    mkdir(DIR_PATH, 0777);
    if (!data_load(&db, SAVE_PATH)) {
        struct stat sb;
        if (!stat(SAVE_PATH, &sb)) {          /* never overwrite a file we could not read */
            rename(SAVE_PATH, DIR_PATH "/data.broken.txt");
            say("Save unreadable: kept as data.broken.txt");
        }
        data_defaults(&db);
    }

    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    w_seed = (u32)(svcGetSystemTick() ^ osGetTime());
    srand(w_seed);
    load_trainer();
    LightEvent_Init(&w_go, RESET_ONESHOT);
    Thread th = threadCreate(worker, NULL, 32*1024, prio+1, -2, false);

    u64 last_frame = 0;
    while (aptMainLoop() && !quit_flag) {
        update();                                   /* input is polled about every millisecond */
        pump_scramble();
        u64 ms = osGetTime();
        if (ms - last_frame >= 16 && C3D_FrameBegin(C3D_FRAME_NONBLOCK)) {
            last_frame = ms;
            C2D_TextBufClear(tbuf);
            C2D_TargetClear(top, C_BG);
            C2D_SceneBegin(top);
            draw_top();
            C2D_TargetClear(bot, C_BG);
            C2D_SceneBegin(bot);
            nhit = 0;
            draw_bottom();
            if (ms < toast_until) { rect(0, 112, 320, 24, C_YELL); ctext(160, 116, 0.48f, C_BG, toast); }
            C3D_FrameEnd(0);
        }
        svcSleepThread(1000000);                    /* lets the scramble thread run */
    }

    data_save(&db, SAVE_PATH);
    if (th) {
        __atomic_store_n(&w_quit, 1, __ATOMIC_RELEASE);
        LightEvent_Signal(&w_go);
        threadJoin(th, U64_MAX);
        threadFree(th);
    }
    C2D_TextBufDelete(tbuf);
    C2D_Fini();
    C3D_Fini();
    gfxExit();
    return 0;
}
