#include "data.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

int solve_value(const Solve *s) {
    if (s->pen == PEN_DNF) return DNF_TIME;
    return s->ms + (s->pen == PEN_PLUS2 ? 2000 : 0);
}
static int cmp(const void *a, const void *b) {
    int x = *(const int*)a, y = *(const int*)b; return (x > y) - (x < y);
}
#define BIG 0x7FFFFFFF
int stat_average(const Session *s, int end, int n) {
    if (n < 3 || end >= s->n || end-n+1 < 0) return NO_STAT;
    static int v[1000];
    if (n > 1000) return NO_STAT;
    for (int i = 0; i < n; i++) { int t = solve_value(&s->s[end-i]); v[i] = t == DNF_TIME ? BIG : t; }
    qsort(v, n, sizeof *v, cmp);
    int trim = (n + 19) / 20;                       /* 5% each side, rounded up */
    long long sum = 0;
    for (int i = trim; i < n-trim; i++) { if (v[i] == BIG) return DNF_TIME; sum += v[i]; }
    int k = n - 2*trim;
    return (int)((sum + k/2) / k);
}
int stat_mean3(const Session *s, int end) {
    if (end >= s->n || end < 2) return NO_STAT;
    int sum = 0;
    for (int i = 0; i < 3; i++) { int t = solve_value(&s->s[end-i]); if (t == DNF_TIME) return DNF_TIME; sum += t; }
    return (sum + 1) / 3;
}
int stat_best_average(const Session *s, int n) {
    int best = NO_STAT;
    for (int e = n-1; e < s->n; e++) {
        int v = n == 1 ? solve_value(&s->s[e]) : n == 3 ? stat_mean3(s, e) : stat_average(s, e, n);
        if (v >= 0 && (best < 0 || v < best)) best = v;
        else if (v == DNF_TIME && best == NO_STAT) best = DNF_TIME;
    }
    return best;
}
int stat_session_mean(const Session *s, int *solved, int *stddev) {
    double sum = 0, sq = 0; int k = 0;
    for (int i = 0; i < s->n; i++) { int t = solve_value(&s->s[i]); if (t >= 0) { sum += t; sq += (double)t*t; k++; } }
    if (solved) *solved = k;
    if (stddev) *stddev = k > 1 ? (int)(sqrt(fmax(0, (sq - sum*sum/k) / (k-1))) + 0.5) : NO_STAT;
    return k ? (int)(sum/k + 0.5) : NO_STAT;
}
int stat_worst(const Session *s) {
    int w = NO_STAT;
    for (int i = 0; i < s->n; i++) { int t = solve_value(&s->s[i]); if (t > w) w = t; }
    return w;
}
void format_time(int ms, char *out, int len) {
    if (ms == DNF_TIME) { snprintf(out, len, "DNF"); return; }
    if (ms < 0) { snprintf(out, len, "-"); return; }
    int cs = (ms % 1000) / 10, s = ms / 1000, m = s / 60;
    if (m) snprintf(out, len, "%d:%02d.%02d", m, s % 60, cs);
    else snprintf(out, len, "%d.%02d", s, cs);
}

Session *data_add_session(Data *d, const char *name, CubeEvent ev) {
    if (d->count >= MAX_SESSIONS) return NULL;
    Session *s = &d->ses[d->count++];
    memset(s, 0, sizeof *s);
    snprintf(s->name, NAME_LEN, "%s", name);
    for (char *p = s->name; *p; p++) if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    s->ev = ev;
    return s;
}
void data_clear_session(Session *s) {
    for (int i = 0; i < s->n; i++) free(s->s[i].scramble);
    free(s->s); s->s = NULL; s->n = s->cap = 0;
}
void data_delete_session(Data *d, int i) {
    if (i < 0 || i >= d->count || d->count == 1) return;
    data_clear_session(&d->ses[i]);
    memmove(&d->ses[i], &d->ses[i+1], (d->count-i-1) * sizeof(Session));
    d->count--;
    if (d->set.current > i || d->set.current >= d->count) d->set.current--;
}
bool data_add_solve(Session *s, int ms, Penalty p, int64_t when, const char *scr) {
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap*2 : 64;
        Solve *ns = realloc(s->s, cap * sizeof *ns);
        if (!ns) return false;
        s->s = ns; s->cap = cap;
    }
    char *copy = strdup(scr);
    if (!copy) return false;
    for (char *c = copy; *c; c++) if (*c == '\n' || *c == '\t') *c = ' ';
    s->s[s->n++] = (Solve){ms, p, when, copy};
    return true;
}
void data_delete_solve(Session *s, int i) {
    if (i < 0 || i >= s->n) return;
    free(s->s[i].scramble);
    memmove(&s->s[i], &s->s[i+1], (s->n-i-1) * sizeof(Solve));
    s->n--;
}
void data_defaults(Data *d) {
    memset(d, 0, sizeof *d);
    d->set = (Settings){.inspection = true, .hide_time = false, .hold_ms = 300, .current = 0};
    data_add_session(d, "3x3", EV_333);
}

/* Text format: header, "G" settings, "S <event> <name>" per session, "T" per solve */
static bool load_file(Data *d, const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return false;
    static char line[SCRAMBLE_LEN + 128];
    if (!fgets(line, sizeof line, f) || strncmp(line, "CUBETIMER 1", 11)) { fclose(f); return false; }
    memset(d, 0, sizeof *d);
    d->set = (Settings){.inspection = true, .hold_ms = 300};
    Session *s = NULL; bool ended = false;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        int a, b, c, e, off = 0; long long when;
        if (sscanf(line, "G %d %d %d %d", &a, &b, &c, &e) == 4) {
            d->set = (Settings){.inspection = a, .hide_time = b, .hold_ms = c, .current = e};
        } else if (sscanf(line, "S %d %n", &a, &off) == 1 && off) {
            s = data_add_session(d, line+off, a >= 0 && a < EV_COUNT ? (CubeEvent)a : EV_333);
        } else if (s && sscanf(line, "T %d %d %lld %n", &a, &b, &when, &off) == 3 && off) {
            data_add_solve(s, a, b >= 0 && b <= PEN_DNF ? (Penalty)b : PEN_OK, when, line+off);
        } else if (!strcmp(line, "END")) ended = true;
    }
    fclose(f);
    if (!ended || !d->count) { for (int i = 0; i < d->count; i++) data_clear_session(&d->ses[i]); d->count = 0; return false; }
    if (d->set.current < 0 || d->set.current >= d->count) d->set.current = 0;
    return true;
}
bool data_load(Data *d, const char *path) {
    char alt[256];
    if (load_file(d, path)) return true;
    snprintf(alt, sizeof alt, "%s.tmp", path); if (load_file(d, alt)) return true;
    snprintf(alt, sizeof alt, "%s.bak", path); return load_file(d, alt);
}
bool data_save(const Data *d, const char *path) {
    char tmp[256], bak[256];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    snprintf(bak, sizeof bak, "%s.bak", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return false;
    fprintf(f, "CUBETIMER 1\nG %d %d %d %d\n", d->set.inspection, d->set.hide_time, d->set.hold_ms, d->set.current);
    for (int i = 0; i < d->count; i++) {
        const Session *s = &d->ses[i];
        fprintf(f, "S %d %s\n", s->ev, s->name);
        for (int j = 0; j < s->n; j++)
            fprintf(f, "T %d %d %lld %s\n", (int)s->s[j].ms, s->s[j].pen, (long long)s->s[j].when, s->s[j].scramble);
    }
    fputs("END\n", f);
    bool ok = !ferror(f);
    if (fclose(f) || !ok) return false;
    remove(bak);
    rename(path, bak);             /* fails harmlessly on first save */
    return rename(tmp, path) == 0;
}
bool data_export_csv(const Session *s, const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) return false;
    fputs("number,time,penalty,date,scramble\n", f);
    for (int i = 0; i < s->n; i++) {
        char t[24], date[32] = ""; time_t w = (time_t)s->s[i].when;
        struct tm *tm = gmtime(&w);          /* 3DS clock is already local time */
        if (tm) strftime(date, sizeof date, "%Y-%m-%d %H:%M:%S", tm);
        format_time(solve_value(&s->s[i]), t, sizeof t);
        fprintf(f, "%d,%s,%s,%s,\"%s\"\n", i+1, t,
                s->s[i].pen == PEN_PLUS2 ? "+2" : s->s[i].pen == PEN_DNF ? "DNF" : "", date, s->s[i].scramble);
    }
    bool ok = !ferror(f);
    return !fclose(f) && ok;
}
