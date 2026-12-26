#pragma once
#include "scramble.h"
#include <stdbool.h>
#define MAX_SESSIONS 64
#define NAME_LEN 24
#define DNF_TIME (-1)
#define NO_STAT  (-2)
typedef enum { PEN_OK, PEN_PLUS2, PEN_DNF } Penalty;
typedef struct { int32_t ms; uint8_t pen; int64_t when; char *scramble; } Solve;
typedef struct { char name[NAME_LEN]; CubeEvent ev; Solve *s; int n, cap; } Session;
typedef struct { bool inspection, hide_time; int hold_ms; int current; } Settings;
typedef struct { Session ses[MAX_SESSIONS]; int count; Settings set; } Data;

int  solve_value(const Solve *s);                              /* ms incl. penalty, or DNF_TIME */
int  stat_average(const Session *s, int end, int n);           /* trimmed average of n ending at index end */
int  stat_mean3(const Session *s, int end);
int  stat_best_average(const Session *s, int n);               /* n: 1, 3 (mean), or average size */
int  stat_session_mean(const Session *s, int *solved, int *stddev);
int  stat_worst(const Session *s);
void format_time(int ms, char *out, int len);

Session *data_add_session(Data *d, const char *name, CubeEvent ev);
void data_delete_session(Data *d, int i);
bool data_add_solve(Session *s, int ms, Penalty p, int64_t when, const char *scramble);
void data_delete_solve(Session *s, int i);
void data_clear_session(Session *s);
void data_defaults(Data *d);
bool data_load(Data *d, const char *path);
bool data_save(const Data *d, const char *path);
bool data_export_csv(const Session *s, const char *path);
