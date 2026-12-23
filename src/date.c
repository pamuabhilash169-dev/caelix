/* date module: timestamps (whole seconds since 1970-01-01 UTC) <-> calendar dates.
 * Functions without a suffix use the local time zone (TZ / device setting);
 * the *_utc twins use UTC. Month and weekday names are always English. */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "caelix.h"
#include <time.h>
#include <math.h>

static const char *DAY_NAMES[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
static const char *MONTH_NAMES[] = {"January", "February", "March", "April", "May", "June", "July",
                                    "August", "September", "October", "November", "December"};

static bool leap(long long y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
static int dim(long long y, int m) {
    static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && leap(y) ? 29 : d[m - 1];
}

static time_t ts_arg(Value v, const char *fn, int line) {
    double d;
    if (v.t == V_INT) d = (double)v.as.i;
    else if (v.t == V_FLOAT) d = floor(v.as.f);
    else rt_error(line, "date.%s expects a timestamp (Int or Float seconds) but got %s", fn, type_name(v));
    if (!(d > -9.0e12 && d < 9.0e12)) rt_error(line, "date.%s: timestamp out of range", fn);
    return (time_t)d;
}

static long long int_arg(Value v, const char *fn, const char *what, int line) {
    if (v.t != V_INT) rt_error(line, "date.%s: %s must be an Int but got %s", fn, what, type_name(v));
    return v.as.i;
}

static const char *str_arg(Value v, const char *fn, const char *what, int line) {
    if (v.t != V_STR) rt_error(line, "date.%s: %s must be a String but got %s", fn, what, type_name(v));
    return v.as.s;
}

/* Android's libc (bionic) gets the offset wrong for local times before the first DST transition it has computed
 * when TZ is a POSIX rule string such as EST5EDT,M3.2.0,M11.1.0: the epoch, a winter instant, comes out in daylight
 * time. A rule string has no history anyway, and the Gregorian calendar repeats exactly every 28 years between
 * 1901 and 2100 (same weekdays, same leap years), so such early times are computed 28*k years later, where every
 * libc agrees, and shifted back. Zone names/tzdata files (and unset TZ) are left to the system. */
#define CYCLE_YEARS 28
#define CYCLE_SECS  883612800LL                 /* 28 years = 10227 days */
#define SAFE_FROM   63072000LL                  /* 1972-01-01 UTC: past the first transitions on every libc */
#define SHIFT_MIN   (-2177452800LL)             /* 1901-01-01 UTC */
static bool tz_is_rule(void) {
    const char *tz = getenv("TZ");
    return tz && tz[0] != ':' && strchr(tz, ',') != NULL;
}

static void breakdown(time_t t, bool utc, struct tm *out, const char *fn, int line) {
    long long k = 0;
    if (!utc && (long long)t < SAFE_FROM && (long long)t >= SHIFT_MIN && tz_is_rule())
        k = ((SAFE_FROM - (long long)t) + CYCLE_SECS - 1) / CYCLE_SECS;
    time_t t2 = t + (time_t)(k * CYCLE_SECS);
    if (!(utc ? gmtime_r(&t2, out) : localtime_r(&t2, out))) rt_error(line, "date.%s: timestamp out of range", fn);
    out->tm_year -= (int)(k * CYCLE_YEARS);
}

static time_t build(struct tm *tm, bool utc) {
    tm->tm_isdst = -1;
    if (utc) return timegm(tm);
    long long k = 0;
    int year = tm->tm_year + 1900;                       /* the cycle also holds for 1901-03-01 .. 2100-02-28 */
    if (year >= 1901 && year < 1972 && tz_is_rule()) k = (1972 - year + CYCLE_YEARS - 1) / CYCLE_YEARS;
    tm->tm_year += (int)(k * CYCLE_YEARS);
    time_t t = mktime(tm);
    if (k && t != (time_t)-1) {
        t -= (time_t)(k * CYCLE_SECS);
        tm->tm_year -= (int)(k * CYCLE_YEARS);
    }
    return t;
}

/* ------------------------------------------------------------------ parts */
static Value parts(Value *a, int line, bool utc) {
    struct tm tm;
    time_t t = ts_arg(a[0], "parts", line);
    breakdown(t, utc, &tm, "parts", line);
    Map *m = map_new();
    Value res = v_map(m);
    int wd = (tm.tm_wday + 6) % 7;     /* 0 = Monday */
    map_set(m, "year", v_int(tm.tm_year + 1900));
    map_set(m, "month", v_int(tm.tm_mon + 1));
    map_set(m, "day", v_int(tm.tm_mday));
    map_set(m, "hour", v_int(tm.tm_hour));
    map_set(m, "minute", v_int(tm.tm_min));
    map_set(m, "second", v_int(tm.tm_sec));
    map_set(m, "weekday", v_int(wd + 1));
    map_set(m, "weekday_name", v_str(vy_strdup(DAY_NAMES[wd])));
    map_set(m, "month_name", v_str(vy_strdup(MONTH_NAMES[tm.tm_mon])));
    map_set(m, "yday", v_int(tm.tm_yday + 1));
    map_set(m, "timestamp", v_int((long long)t));
    return res;
}
static Value d_parts(Value *a, int n, int line) { (void)n; return parts(a, line, false); }
static Value d_parts_utc(Value *a, int n, int line) { (void)n; return parts(a, line, true); }

/* ------------------------------------------------------------------- make */
static Value make(Value *a, int n, int line, bool utc) {
    const char *fn = utc ? "make_utc" : "make";
    long long y = int_arg(a[0], fn, "year", line), mo = int_arg(a[1], fn, "month", line), d = int_arg(a[2], fn, "day", line);
    long long h = n > 3 ? int_arg(a[3], fn, "hour", line) : 0;
    long long mi = n > 4 ? int_arg(a[4], fn, "minute", line) : 0;
    long long s = n > 5 ? int_arg(a[5], fn, "second", line) : 0;
    if (y < 1 || y > 9999) rt_error(line, "date.%s: year must be 1 to 9999", fn);
    if (mo < 1 || mo > 12) rt_error(line, "date.%s: month must be 1 to 12", fn);
    if (d < 1 || d > dim(y, (int)mo)) rt_error(line, "date.%s: day must be 1 to %d for %lld-%02lld", fn, dim(y, (int)mo), y, mo);
    if (h < 0 || h > 23) rt_error(line, "date.%s: hour must be 0 to 23", fn);
    if (mi < 0 || mi > 59) rt_error(line, "date.%s: minute must be 0 to 59", fn);
    if (s < 0 || s > 59) rt_error(line, "date.%s: second must be 0 to 59", fn);
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_year = (int)(y - 1900); tm.tm_mon = (int)(mo - 1); tm.tm_mday = (int)d;
    tm.tm_hour = (int)h; tm.tm_min = (int)mi; tm.tm_sec = (int)s;
    time_t t = build(&tm, utc);
    struct tm back;
    breakdown(t, utc, &back, fn, line);
    if (back.tm_hour != h || back.tm_mday != d || back.tm_min != mi)
        rt_error(line, "date.%s: that local time does not exist (daylight-saving gap)", fn);
    return v_int((long long)t);
}
static Value d_make(Value *a, int n, int line) { return make(a, n, line, false); }
static Value d_make_utc(Value *a, int n, int line) { return make(a, n, line, true); }

/* ----------------------------------------------------------------- format */
static Value format(Value *a, int line, bool utc) {
    const char *fn = utc ? "format_utc" : "format";
    struct tm tm;
    breakdown(ts_arg(a[0], fn, line), utc, &tm, fn, line);
    const char *f = str_arg(a[1], fn, "format", line);
    if (!*f) return v_str(vy_strdup(""));
    char buf[1024];
    if (strftime(buf, sizeof buf, f, &tm) == 0) rt_error(line, "date.%s: the format produced no output or was too long", fn);
    return v_str(vy_strdup(buf));
}
static Value d_format(Value *a, int n, int line) { (void)n; return format(a, line, false); }
static Value d_format_utc(Value *a, int n, int line) { (void)n; return format(a, line, true); }

/* ------------------------------------------------------------------ parse */
static Value parse(Value *a, int line, bool utc) {
    const char *fn = utc ? "parse_utc" : "parse";
    const char *text = str_arg(a[0], fn, "text", line), *f = str_arg(a[1], fn, "format", line);
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_mday = 1;
    tm.tm_year = 70;
    const char *end = strptime(text, f, &tm);
    while (end && (*end == ' ' || *end == '\t')) end++;
    if (!end || *end) rt_error(line, "date.%s: \"%s\" does not match the format \"%s\"", fn, text, f);
    long long y = tm.tm_year + 1900;
    if (tm.tm_mon < 0 || tm.tm_mon > 11 || tm.tm_mday < 1 || tm.tm_mday > dim(y, tm.tm_mon + 1))
        rt_error(line, "date.%s: \"%s\" is not a real date", fn, text);
    return v_int((long long)build(&tm, utc));
}
static Value d_parse(Value *a, int n, int line) { (void)n; return parse(a, line, false); }
static Value d_parse_utc(Value *a, int n, int line) { (void)n; return parse(a, line, true); }

/* -------------------------------------------------------------------- add */
static long long floordiv(long long a, long long b) { long long q = a / b; return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q; }

static Value add(Value *a, int line, bool utc) {
    const char *fn = utc ? "add_utc" : "add";
    time_t t = ts_arg(a[0], fn, line);
    const char *unit = str_arg(a[1], fn, "unit", line);
    long long n = int_arg(a[2], fn, "amount", line);
    if (n > 1000000000LL || n < -1000000000LL) rt_error(line, "date.%s: amount out of range", fn);
    long long mult = 0;
    if (!strcmp(unit, "seconds") || !strcmp(unit, "second")) mult = 1;
    else if (!strcmp(unit, "minutes") || !strcmp(unit, "minute")) mult = 60;
    else if (!strcmp(unit, "hours") || !strcmp(unit, "hour")) mult = 3600;
    if (mult) return v_int((long long)t + n * mult);

    struct tm tm;
    breakdown(t, utc, &tm, fn, line);
    if (!strcmp(unit, "days") || !strcmp(unit, "day")) tm.tm_mday += (int)n;
    else if (!strcmp(unit, "weeks") || !strcmp(unit, "week")) tm.tm_mday += (int)(n * 7);
    else if (!strcmp(unit, "months") || !strcmp(unit, "month") || !strcmp(unit, "years") || !strcmp(unit, "year")) {
        long long months = (unit[0] == 'y') ? n * 12 : n;
        long long total = (long long)tm.tm_year * 12 + tm.tm_mon + months;
        long long y = floordiv(total, 12);
        int mo = (int)(total - y * 12);
        if (y + 1900 < 1 || y + 1900 > 9999) rt_error(line, "date.%s: result is outside years 1 to 9999", fn);
        tm.tm_year = (int)y;
        tm.tm_mon = mo;
        int maxd = dim(y + 1900, mo + 1);
        if (tm.tm_mday > maxd) tm.tm_mday = maxd;     /* Jan 31 + 1 month = Feb 28/29 */
    } else rt_error(line, "date.%s: unknown unit \"%s\" (use seconds, minutes, hours, days, weeks, months or years)", fn, unit);
    return v_int((long long)build(&tm, utc));
}
static Value d_add(Value *a, int n, int line) { (void)n; return add(a, line, false); }
static Value d_add_utc(Value *a, int n, int line) { (void)n; return add(a, line, true); }

/* ------------------------------------------------------------------- diff */
static Value diff(Value *a, int line, bool utc) {
    const char *fn = utc ? "diff_utc" : "diff";
    time_t t1 = ts_arg(a[0], fn, line), t2 = ts_arg(a[1], fn, line);
    const char *unit = str_arg(a[2], fn, "unit", line);
    double secs = (double)t2 - (double)t1;
    if (!strcmp(unit, "seconds")) return v_float(secs);
    if (!strcmp(unit, "minutes")) return v_float(secs / 60.0);
    if (!strcmp(unit, "hours")) return v_float(secs / 3600.0);
    if (!strcmp(unit, "days")) return v_float(secs / 86400.0);
    if (!strcmp(unit, "weeks")) return v_float(secs / 604800.0);
    if (!strcmp(unit, "months") || !strcmp(unit, "years")) {
        struct tm x, y;
        breakdown(t1, utc, &x, fn, line);
        breakdown(t2, utc, &y, fn, line);
        long long months = ((long long)y.tm_year - x.tm_year) * 12 + (y.tm_mon - x.tm_mon);
        long long ra = (((long long)x.tm_mday * 24 + x.tm_hour) * 60 + x.tm_min) * 60 + x.tm_sec;
        long long rb = (((long long)y.tm_mday * 24 + y.tm_hour) * 60 + y.tm_min) * 60 + y.tm_sec;
        if (months > 0 && rb < ra) months--;          /* only whole months/years count */
        if (months < 0 && rb > ra) months++;
        return v_int(unit[0] == 'y' ? months / 12 : months);
    }
    rt_error(line, "date.%s: unknown unit \"%s\" (use seconds, minutes, hours, days, weeks, months or years)", fn, unit);
}
static Value d_diff(Value *a, int n, int line) { (void)n; return diff(a, line, false); }
static Value d_diff_utc(Value *a, int n, int line) { (void)n; return diff(a, line, true); }

/* ------------------------------------------------------------------ misc */
static Value d_now(Value *a, int n, int line) {
    (void)a; (void)n; (void)line;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return v_float((double)ts.tv_sec + ts.tv_nsec / 1e9);
}
static Value d_today(Value *a, int n, int line) {
    (void)a; (void)n;
    Value now = v_int((long long)time(NULL));
    return parts(&now, line, false);
}
static Value d_is_leap(Value *a, int n, int line) { (void)n; return v_bool(leap(int_arg(a[0], "is_leap", "year", line))); }
static Value d_days_in_month(Value *a, int n, int line) {
    (void)n;
    long long y = int_arg(a[0], "days_in_month", "year", line), m = int_arg(a[1], "days_in_month", "month", line);
    if (m < 1 || m > 12) rt_error(line, "date.days_in_month: month must be 1 to 12");
    return v_int(dim(y, (int)m));
}

static const Native date_fns[] = {
    {"now", 0, 0, d_now}, {"today", 0, 0, d_today},
    {"parts", 1, 1, d_parts}, {"parts_utc", 1, 1, d_parts_utc},
    {"make", 3, 6, d_make}, {"make_utc", 3, 6, d_make_utc},
    {"format", 2, 2, d_format}, {"format_utc", 2, 2, d_format_utc},
    {"parse", 2, 2, d_parse}, {"parse_utc", 2, 2, d_parse_utc},
    {"add", 3, 3, d_add}, {"add_utc", 3, 3, d_add_utc},
    {"diff", 3, 3, d_diff}, {"diff_utc", 3, 3, d_diff_utc},
    {"is_leap", 1, 1, d_is_leap}, {"days_in_month", 2, 2, d_days_in_month},
};

Value date_module(void) {
    Map *m = map_new();
    Value res = v_map(m);
    for (size_t i = 0; i < sizeof date_fns / sizeof date_fns[0]; i++) {
        Value v = {V_NATIVE, {0}};
        v.as.native = &date_fns[i];
        map_set(m, date_fns[i].name, v);
    }
    return res;
}
