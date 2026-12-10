/*
 * AUTODST.PRG - automatic daylight saving time switching for the Atari ST
 *
 * The program belongs in the AUTO folder, stays resident and changes the
 * system clock at the points in time defined in AUTODST.INI (root folder of
 * the boot drive). The current status (status=0/1) is kept up to date
 * directly in the INI file; comments are preserved.
 *
 * How it works
 * ------------
 * - At startup: read the INI, check the clock against the rules and correct
 *   it if necessary, then hook into the GEMDOS trap (#1) via XBRA and stay
 *   resident.
 * - At runtime: at most once per second (200 Hz counter), on the next GEMDOS
 *   call, the hook checks whether the clock has to be changed. The check is
 *   state-based (rules + status), so a missed change is caught up on the next
 *   GEMDOS call.
 * - If the clock is set manually (jump of JUMP_MIN minutes or more compared
 *   to the 200 Hz counter), the status is derived from the new time instead
 *   of "correcting" the clock.
 *
 * Meaning of the rules (see AUTODST.INI)
 * --------------------------------------
 *   from=  time of the change to DST, as shown by the clock in STANDARD time
 *   to=    time of the change to standard time, as shown by the clock in DST
 *   (EU: from=Sun-1 Mar 02:00 -> 03:00,  to=Sun-1 Oct 03:00 -> 02:00)
 *   Day: weekday + counter, 1..4 = first..fourth, -1..-4 = last..fourth to last
 *   ("Sun+2" is accepted as well). Time 24:00 = end of the day. If "to" lies
 *   before "from" in the year (southern hemisphere), this is handled
 *   automatically.
 *
 * Macro GEMDOS_ONLY (default: 0; the Makefile sets -DGEMDOS_ONLY)
 * ---------------------------------------------------------------
 *   GEMDOS_ONLY=1  I/O (reading the INI, messages) and reading/setting the
 *                  clock with GEMDOS only (Fopen/Fread/Cconws/Tgetdate/
 *                  Tsettime ...).
 *   GEMDOS_ONLY=0  At startup additionally stdio.h (fopen/fgetc/fputs) and
 *                  time.h (time/localtime) for the INI, messages and the
 *                  current time.
 *   The resident part ALWAYS uses GEMDOS only: it runs in the context of
 *   other processes, and a malloc() of the C library (fopen!) would allocate
 *   memory for the wrong process there. time.h has no function for setting
 *   the clock, so Tsetdate/Tsettime is always used for that.
 *   For time()/localtime(), TZ must not be set (the Atari clock already shows
 *   local time).
 *
 * Compiling (adjust paths)
 * ------------------------
 *   Mintlib:
 *     m68k-atari-mint-gcc -O2 -Wall -s -o autodst.prg autodst.c
 *   libcmini:
 *     m68k-atari-mint-gcc -O2 -Wall -nostdlib -I$LIBCMINI/include \
 *         $LIBCMINI/lib/crt0.o autodst.c -L$LIBCMINI/lib -lcmini -lgcc \
 *         -s -o autodst.prg
 *   GEMDOS only: additionally -DGEMDOS_ONLY
 *
 * Notes: intended for TOS/EmuTOS. Under MiNT/MagiC, GEMDOS calls are handled
 * via the kernel vectors, so the hook may not work there.
 */

#ifndef GEMDOS_ONLY
#define GEMDOS_ONLY 0
#endif

#ifndef INI_FILE
#define INI_FILE "AUTODST.INI"
#endif

#ifndef VERSION
#define VERSION "1.0.0"
#endif

#include <string.h>
#include <mint/osbind.h>
#include <mint/basepage.h>
#if !GEMDOS_ONLY
#include <stdio.h>
#include <time.h>
#endif

#define CHECK_TICKS  200L      /* check interval in 200 Hz ticks = 1 s           */
#define RETRY_TICKS  120000L   /* INI write retry after failure: every 10 min    */
#define JUMP_MIN     5L        /* clock jump of 5+ minutes = set manually        */
#define STACK_SIZE   2048      /* private stack for the hook                     */

#define XSTR(x) #x
#define STR(x)  XSTR(x)

#define HZ_200   (*(volatile long *)0x4baL)
#define XBRA_MAGIC 0x58425241L /* 'XBRA' */
#define ADST_ID    0x41445354L /* 'ADST' */

extern BASEPAGE *_base;

/* ===== BEGIN PURE: pure calculation logic, no system calls ===== */

typedef struct { long year; int mon, mday, hour, min, sec; } dt_t;
typedef struct { int dow, n, mon, hh, mm; } rule_t;

static rule_t rule_from, rule_to;

static __inline__ int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static __inline__ int is_blank(int c) { return c == ' ' || c == '\t'; }
static __inline__ char *skip_blanks(const char *s) { while (is_blank(*s)) s++; return (char *)s; }

static int ieq(const char *a, const char *b)
{
    while (*a && lower(*a) == lower(*b)) { a++; b++; }
    return lower(*a) == lower(*b);
}

static int find3(const char *tab, int cnt, const char *s)
{
    int i, j;
    for (i = 0; i < cnt; i++) {
        for (j = 0; j < 3 && lower(s[j]) == lower(tab[i * 3 + j]); j++)
            ;
        if (j == 3) return i;
    }
    return -1;
}

static __inline__ int get_num(const char **p, int *v)       /* 1..2 digits */
{
    int n = 0, k = 0;
    while (k < 2 && **p >= '0' && **p <= '9') { n = n * 10 + (**p - '0'); (*p)++; k++; }
    *v = n;
    return k > 0;
}

/* Parse rule "Sun-1 Mar 02:00"; 1 = ok, 0 = syntax error */
static int parse_rule(const char *s, rule_t *r)
{
    static const char wd[] = "SunMonTueWedThuFriSat";
    static const char mo[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    int i, sign = 1, hh, mm;

    s = skip_blanks(s);
    if ((i = find3(wd, 7, s)) < 0) return 0;
    r->dow = i; s += 3;

    if (*s == '+') s++;
    else if (*s == '-') { sign = -1; s++; }
    if (*s < '1' || *s > '4') return 0;
    r->n = sign * (*s++ - '0');

    if (!is_blank(*s)) return 0;
    s = skip_blanks(s);
    if ((i = find3(mo, 12, s)) < 0) return 0;
    r->mon = i + 1; s += 3;

    if (!is_blank(*s)) return 0;
    s = skip_blanks(s);
    if (!get_num(&s, &hh) || *s++ != ':' || !get_num(&s, &mm)) return 0;
    if (hh > 24 || mm > 59 || (hh == 24 && mm != 0)) return 0;
    r->hh = hh; r->mm = mm;

    s = skip_blanks(s);

    return *s == 0 || *s == '#';
}

static __inline__ int is_leap(long y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

static __inline__ int days_in_month(long y, int m)
{
    static const char t[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return (m == 2 && is_leap(y)) ? 29 : t[m - 1];
}

static long days_from_civil(long y, int m, int d)   /* days since 1970-01-01, y >= 0 */
{
    long era, yoe, doy, doe;
    if (m <= 2) y--;
    era = y / 400;
    yoe = y - era * 400;
    doy = (153L * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097L + doe - 719468L;
}

static __inline__ void civil_from_days(long z, long *y, int *m, int *d)
{
    long era, doe, yoe, doy, mp;
    z += 719468L;
    era = z / 146097L;
    doe = z - era * 146097L;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp  = (5 * doy + 2) / 153;
    *d  = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m  = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y  = yoe + era * 400 + (*m <= 2);
}

static __inline__ int weekday(long y, int m, int d)            /* 0 = Sunday */
{
    return (int)((days_from_civil(y, m, d) + 4) % 7);
}

static __inline__ long day_of_year(long y, int m, int d)       /* 0-based */
{
    static const short cum[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    return cum[m - 1] + d - 1 + (m > 2 && is_leap(y));
}

static __inline__ long abs_minutes(const dt_t *t)
{
    return days_from_civil(t->year, t->mon, t->mday) * 1440L + t->hour * 60L + t->min;
}

static void add_minutes(dt_t *t, long delta)
{
    long days = days_from_civil(t->year, t->mon, t->mday);
    long mins = t->hour * 60L + t->min + delta;
    while (mins < 0)     { mins += 1440; days--; }
    while (mins >= 1440) { mins -= 1440; days++; }
    civil_from_days(days, &t->year, &t->mon, &t->mday);
    t->hour = (int)(mins / 60);
    t->min  = (int)(mins % 60);
}

/* Day of the month the rule falls on in year y */
static int rule_day(long y, const rule_t *r)
{
    int d, last;
    if (r->n > 0) {
        d = 1 + (r->dow - weekday(y, r->mon, 1) + 7) % 7;
        return d + (r->n - 1) * 7;
    }
    last = days_in_month(y, r->mon);
    d = last - (weekday(y, r->mon, last) - r->dow + 7) % 7;
    return d + (r->n + 1) * 7;
}

/* Minute of the year at which the rule applies (24:00 is counted linearly) */
static __inline__ long rule_minute(long y, const rule_t *r)
{
    return (day_of_year(y, r->mon, rule_day(y, r)) * 24L + r->hh) * 60L + r->mm;
}

/*
 * Should DST apply at time "now" if the clock currently runs in state cur_dst
 * (0 = standard time, 1 = DST)? The comparison is done in standard time.
 * "to" is given in DST and is therefore shifted by 60 minutes.
 */
static int dst_wanted(const dt_t *now, int cur_dst)
{
    dt_t s = *now;
    long m_from, m_to, m_now;

    if (cur_dst) add_minutes(&s, -60L);
    m_from = rule_minute(s.year, &rule_from);
    m_to   = rule_minute(s.year, &rule_to) - 60L;
    m_now  = (day_of_year(s.year, s.mon, s.mday) * 24L + s.hour) * 60L + s.min;

    if (m_from < m_to)
        return m_now >= m_from && m_now < m_to;
    return m_now >= m_from || m_now < m_to;         /* southern hemisphere */
}

/* ===== END PURE ===== */

/* ---------- Resident state ---------- */

static char  ini_path[20] = "?:\\" INI_FILE;
static long  ini_off;               /* file offset of the digit after "status=" */
static int   status;                /* 0 = standard time, 1 = DST               */
static int   ini_dirty;             /* status not yet written to the INI        */
static int   ini_wait;              /* last write attempt failed                */
static long  ini_retry;             /* HZ_200 time of the next attempt          */
static long  last_min, last_hz;     /* last measurement for jump detection      */
static int   last_valid;

/* Link to the assembler stub (explicit symbol names, independent of the "_" prefix) */
extern long adst_old __asm__("adst_old");
extern void adst_gemdos(void) __asm__("adst_gemdos");
extern void adst_critic(void) __asm__("adst_critic");
volatile long  adst_next __asm__("adst_next");
volatile short adst_busy __asm__("adst_busy");
__attribute__((aligned(2))) char adst_stack[STACK_SIZE] __asm__("adst_stack");
void adst_check(void) __asm__("adst_check");

/*
 * GEMDOS hook (XBRA ID "ADST"). Runs in supervisor mode, checks with minimal
 * effort whether the next check is due, and then calls adst_check() on a
 * private stack. Afterwards it continues unchanged to the original GEMDOS.
 * adst_busy prevents recursion, because adst_check() itself calls GEMDOS.
 * The code is placed in the data segment so that the old-vector cell of the
 * XBRA structure is writable.
 */
__asm__(
    "       .data\n"
    "       .even\n"
    "       .ascii  \"XBRA\"\n"
    "       .ascii  \"ADST\"\n"
    "adst_old:\n"
    "       .long   0\n"
    "       .globl  adst_old\n"
    "       .globl  adst_gemdos\n"
    "adst_gemdos:\n"
    "       movl    %d0,%sp@-\n"
    "       movl    0x4ba,%d0\n"
    "       subl    adst_next,%d0\n"
    "       bmi     2f\n"
    "       tstw    adst_busy\n"
    "       bne     2f\n"
    "       moveml  %d1-%d2/%a0-%a2,%sp@-\n"
    "       movl    %sp,%a0\n"
    "       lea     adst_stack+" STR(STACK_SIZE) ",%sp\n"
    "       movl    %a0,%sp@-\n"
    "       movw    #1,adst_busy\n"
    "       jsr     adst_check\n"
    "       clrw    adst_busy\n"
    "       movl    %sp@,%sp\n"
    "       moveml  %sp@+,%d1-%d2/%a0-%a2\n"
    "2:     movl    %sp@+,%d0\n"
    "       movl    adst_old,%sp@-\n"
    "       rts\n"
    "       .text\n"
    "       .even\n"
    "       .globl  adst_critic\n"
    "adst_critic:\n"                     /* critical error handler: return error code */
    "       movw    %sp@(4),%d0\n"
    "       extl    %d0\n"
    "       rts\n"
);

/* ---------- Clock (always set via GEMDOS) ---------- */

static void gem_clock_get(dt_t *d)
{
    unsigned short dd, tt;

    do {                                    /* catch date change at midnight */
        dd = (unsigned short)Tgetdate();
        tt = (unsigned short)Tgettime();
    } while (dd != (unsigned short)Tgetdate());

    d->year = 1980L + (dd >> 9);
    d->mon  = (dd >> 5) & 15;
    d->mday = dd & 31;
    d->hour = tt >> 11;
    d->min  = (tt >> 5) & 63;
    d->sec  = (tt & 31) * 2;                /* GEMDOS: 2 s resolution only */
}

static __inline__ void gem_clock_set(const dt_t *d)
{
    Tsetdate((unsigned short)(((d->year - 1980L) << 9) | (d->mon << 5) | d->mday));
    Tsettime((unsigned short)((d->hour << 11) | (d->min << 5) | (d->sec / 2)));
}

/*
 * Write status to the INI: only the single digit is overwritten. The byte is
 * checked first, so that nothing is destroyed if the file was changed or the
 * floppy was swapped in the meantime.
 */
static __inline__ int ini_store(void)
{
    char c = (char)('0' + status), old;
    long h = Fopen(ini_path, 2);            /* read/write, do not truncate */
    int  ok = 0;

    if (h < 0) return 0;
    if (Fseek(ini_off, (short)h, 0) == ini_off && Fread((short)h, 1L, &old) == 1
            && (old == '0' || old == '1')) {
        if (old == c)
            ok = 1;
        else if (Fseek(ini_off, (short)h, 0) == ini_off)
            ok = Fwrite((short)h, 1L, &c) == 1;
    }
    if (Fclose((short)h) < 0) ok = 0;
    return ok;
}

/* Check the clock against the rules. Returns: clock adjustment in minutes. */
static long dst_sync(const dt_t *now)
{
    int  want = dst_wanted(now, status);
    long delta = 0;

    if (want != status) {
        dt_t n = *now;
        delta = want ? 60L : -60L;
        add_minutes(&n, delta);
        if (n.year >= 1980 && n.year <= 2099)
            gem_clock_set(&n);
        else
            delta = 0;                      /* clock apparently not set: leave it alone */
        status = want;
        ini_dirty = 1;
        ini_wait = 0;                       /* new status: write immediately */
    }
    return delta;
}

/*
 * Write status to the INI if necessary. After a failure (e.g. write-protected
 * floppy) retry only after RETRY_TICKS instead of accessing the drive every
 * second.
 */
static void ini_flush(long hz)
{
    if (!ini_dirty) return;
    if (ini_wait && (long)((unsigned long)hz - (unsigned long)ini_retry) < 0) return;
    if (ini_store()) {
        ini_dirty = 0;
        ini_wait = 0;
    } else {
        ini_wait = 1;
        ini_retry = (long)((unsigned long)hz + (unsigned long)RETRY_TICKS);
    }
}

/* Clock was set manually: derive status from the new time. */
static __inline__ void dst_resync(const dt_t *now)
{
    int w0 = dst_wanted(now, 0);
    int w1 = dst_wanted(now, 1);

    if (w0 == w1 && w0 != status) {         /* only if the time is unambiguous */
        status = w0;
        ini_dirty = 1;
        ini_wait = 0;
    }
}

static __inline__ long lab(long x) { return x < 0 ? -x : x; }

/* Called by the hook (supervisor mode, private stack). */
void adst_check(void) __attribute__((used));
void adst_check(void)
{
    dt_t now;
    long hz = HZ_200, m, expected;
    volatile long *critic = (volatile long *)0x404L;   /* etv_critic */
    long old_critic = *critic;

    /*
     * No critical error dialogs (write-protected or missing floppy) while
     * running inside a foreign GEMDOS call: the AES is not reentrant.
     */
    *critic = (long)adst_critic;
    adst_next = hz + CHECK_TICKS;
    gem_clock_get(&now);
    m = abs_minutes(&now);

    if (last_valid) {
        expected = (long)((unsigned long)hz - (unsigned long)last_hz) / 12000L;
        if (lab((m - last_min) - expected) >= JUMP_MIN)
            dst_resync(&now);
    }
    m += dst_sync(&now);
    ini_flush(hz);
    last_min = m;
    last_hz = hz;
    last_valid = 1;
    *critic = old_critic;
}

/* ---------- I/O at startup ---------- */

static __inline__ void out(const char *s)
{
#if GEMDOS_ONLY
    (void)Cconws(s);
#else
    fputs(s, stdout);
    fflush(stdout);
#endif
}

typedef struct {
#if GEMDOS_ONLY
    long  h;
    short len, pos;
    char  buf[128];
#else
    FILE *fp;
#endif
    long  off;                              /* offset of the next byte */
} ini_t;

static __inline__ int ini_open(ini_t *f, const char *path)
{
    f->off = 0;
#if GEMDOS_ONLY
    f->len = f->pos = 0;
    f->h = Fopen(path, 0);
    return f->h >= 0;
#else
    f->fp = fopen(path, "rb");
    return f->fp != NULL;
#endif
}

static __inline__ int ini_getc(ini_t *f)
{
#if GEMDOS_ONLY
    if (f->pos >= f->len) {
        long n = Fread((short)f->h, (long)sizeof f->buf, f->buf);
        if (n <= 0) return -1;
        f->len = (short)n;
        f->pos = 0;
    }
    f->off++;
    return (unsigned char)f->buf[f->pos++];
#else
    int c = fgetc(f->fp);
    if (c != EOF) f->off++;
    return c;
#endif
}

static __inline__ void ini_close(ini_t *f)
{
#if GEMDOS_ONLY
    Fclose((short)f->h);
#else
    fclose(f->fp);
#endif
}

/* Read a line (without CR/LF); *start = file offset of the line start. 0 = end of file */
static __inline__ int ini_getline(ini_t *f, char *line, int max, long *start)
{
    int c, n = 0;
    *start = f->off;
    while ((c = ini_getc(f)) != -1 && c != '\n') {
        if (c == '\r') continue;
        if (n < max - 1) line[n++] = (char)c;
    }
    line[n] = 0;
    return !(c == -1 && n == 0);
}

static void copy_name(char *dst, const char *s)
{
    int i = 0;
    while (*s && !is_blank(*s) && *s != '#' && i < 11) dst[i++] = *s++;
    dst[i] = 0;
}

/* Read the INI. Returns: NULL on success, otherwise an error message. */
static __inline__ const char *parse_ini(char *tz_std, char *tz_dst)
{
    ini_t f;
    char  line[96];
    long  start;
    int   have_status = 0, have_from = 0, have_to = 0;
    const char *bad = NULL;

    if (!ini_open(&f, ini_path)) return INI_FILE " not found";
    tz_std[0] = tz_dst[0] = 0;

    while (ini_getline(&f, line, (int)sizeof line, &start)) {
        char *key = skip_blanks(line), *val, *e;

        if (*key == 0 || *key == '#') continue;
        val = strchr(key, '=');
        if (val == NULL) continue;
        *val++ = 0;
        for (e = key + strlen(key); e > key && is_blank(e[-1]); ) *--e = 0;
        val = skip_blanks(val);
        for (e = val + strlen(val); e > val && is_blank(e[-1]); ) *--e = 0;

        if (ieq(key, "status")) {
            if ((*val == '0' || *val == '1')
                    && (val[1] == 0 || is_blank(val[1]) || val[1] == '#')) {
                status = *val - '0';
                ini_off = start + (long)(val - line);
                have_status = 1;
            }
        } else if (ieq(key, "tzstd")) {
            copy_name(tz_std, val);
        } else if (ieq(key, "tzdst")) {
            copy_name(tz_dst, val);
        } else if (ieq(key, "from")) {
            if (!parse_rule(val, &rule_from)) { bad = "Invalid from rule"; break; }
            have_from = 1;
        } else if (ieq(key, "to")) {
            if (!parse_rule(val, &rule_to)) { bad = "Invalid to rule"; break; }
            have_to = 1;
        }
    }
    ini_close(&f);

    if (bad) return bad;
    if (!have_status) return "Status missing in " INI_FILE;
    if (!have_from)   return "From rule missing in " INI_FILE;
    if (!have_to)     return "To rule missing in " INI_FILE;
    return NULL;
}

/* Current time at startup (GEMDOS or time.h) */
static __inline__ void clock_now(dt_t *d)
{
#if GEMDOS_ONLY
    gem_clock_get(d);
#else
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);

    if (tm == NULL) { gem_clock_get(d); return; }
    d->year = tm->tm_year + 1900L;
    d->mon  = tm->tm_mon + 1;
    d->mday = tm->tm_mday;
    d->hour = tm->tm_hour;
    d->min  = tm->tm_min;
    d->sec  = tm->tm_sec;
#endif
}

/* ---------- Supervisor helper functions (via Supexec) ---------- */

static long sup_hz(void)      { return HZ_200; }

static long sup_installed(void)             /* search XBRA chain for "ADST" */
{
    long p = *(volatile long *)0x84L;
    int guard;

    for (guard = 0; guard < 32 && p > 12 && !(p & 1); guard++) {
        if (*(long *)(p - 12) != XBRA_MAGIC) break;
        if (*(long *)(p - 8) == ADST_ID) return 1;
        p = *(long *)(p - 4);
    }
    return 0;
}

static long sup_install(void)
{
    volatile long *vec = (volatile long *)0x84L;   /* Trap #1 = GEMDOS */
    adst_old = *vec;
    *vec = (long)adst_gemdos;
    return 0;
}

/* ---------- Main program ---------- */

int main(void)
{
    dt_t  now;
    long  delta;
    char  tz_std[12], tz_dst[12];
    const char *err, *name;

    if (Supexec(sup_installed)) {
        out("AUTODST already installed.\r\n");
        return 0;
    }

    /* Started from the AUTO folder: the current drive is the boot drive */
    ini_path[0] = (char)('A' + (int)Dgetdrv());
    if ((err = parse_ini(tz_std, tz_dst)) != NULL) {
        out("AUTODST: "); out(err); out("\r\n");
        return 1;                           /* do not stay resident */
    }

    clock_now(&now);
    delta = dst_sync(&now);
    ini_flush(Supexec(sup_hz));

    out("AUTODST " VERSION ": ");
    out(status ? "daylight saving time" : "standard time");
    name = status ? tz_dst : tz_std;
    if (*name) { out(" ("); out(name); out(")"); }
    if (delta > 0) out(", clock set forward by one hour.");
    if (delta < 0) out(", clock set back one hour.");
    out("\r\n");

    if (ini_dirty)
        out("AUTODST: Warning - Status couldn't be saved in " INI_FILE "\r\n");

    Supexec(sup_install);
    Ptermres(_base->p_tlen + _base->p_dlen + _base->p_blen + 0x100L, 0);

    return 0;
}
