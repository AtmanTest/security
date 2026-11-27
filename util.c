/* util.c — formatage français, UTF-8, dates, couleurs de gravité. */
#include "security.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

double maintenant(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

/* Remplace tout octet qui n'appartient pas à une séquence UTF-8 valide.
 * Une seule chaîne invalide met cairo en erreur et fait disparaître tout le
 * dessin qui suit, sans message : le nettoyage se fait à l'ingestion. */
void utf8_nettoyer(char *s)
{
    if (!s) return;
    unsigned char *p = (unsigned char *)s;
    size_t n = strlen(s), i = 0, o = 0;
    while (i < n) {
        unsigned char k = p[i];
        size_t l = 0;
        if (k < 0x80) l = 1;
        else if ((k & 0xE0) == 0xC0) l = 2;
        else if ((k & 0xF0) == 0xE0) l = 3;
        else if ((k & 0xF8) == 0xF0) l = 4;

        int bon = l > 0 && i + l <= n;
        if (bon && l >= 2) {
            for (size_t j = 1; j < l; j++)
                if ((p[i + j] & 0xC0) != 0x80) { bon = 0; break; }
            if (bon) {
                /* refus des surlongues et des points de code hors bornes */
                unsigned cp = l == 2 ? (k & 0x1F) : l == 3 ? (k & 0x0F) : (k & 0x07);
                for (size_t j = 1; j < l; j++) cp = (cp << 6) | (p[i + j] & 0x3F);
                if ((l == 2 && cp < 0x80) || (l == 3 && cp < 0x800) ||
                    (l == 4 && cp < 0x10000) || cp > 0x10FFFF ||
                    (cp >= 0xD800 && cp <= 0xDFFF))
                    bon = 0;
            }
        }
        if (bon) {
            memmove(p + o, p + i, l);
            o += l;
            i += l;
        } else {
            p[o++] = '?';
            i++;
        }
    }
    p[o] = 0;
}

void copier_utf8(char *dst, size_t n, const char *src)
{
    if (!dst || n == 0) return;
    if (!src) { dst[0] = 0; return; }
    size_t l = strlen(src);
    if (l >= n) {
        size_t k = n - 1;
        while (k > 0 && ((unsigned char)src[k] & 0xC0) == 0x80) k--;
        l = k;
    }
    memcpy(dst, src, l);
    dst[l] = 0;
    utf8_nettoyer(dst);
}

void fmt_nombre(char *dst, size_t n, long v)
{
    char brut[32];
    snprintf(brut, sizeof brut, "%ld", v < 0 ? -v : v);
    size_t l = strlen(brut), o = 0;
    if (v < 0 && o + 1 < n) dst[o++] = '-';
    for (size_t i = 0; i < l && o + 4 < n; i++) {
        if (i && (l - i) % 3 == 0) {
            dst[o++] = '\xC2';
            dst[o++] = '\xA0';
        }
        dst[o++] = brut[i];
    }
    dst[o] = 0;
}

void fmt_pct(char *dst, size_t n, double v)
{
    if (v <= 0) { snprintf(dst, n, "n.d."); return; }
    if (v >= 0.9995) { snprintf(dst, n, "100 %%"); return; }
    if (v < 0.00005) { snprintf(dst, n, "< 0,01 %%"); return; }
    double p = v * 100;
    char tmp[32];
    if (p >= 10) snprintf(tmp, sizeof tmp, "%.0f", p);
    else if (p >= 1) snprintf(tmp, sizeof tmp, "%.1f", p);
    else snprintf(tmp, sizeof tmp, "%.2f", p);
    for (char *c = tmp; *c; c++) if (*c == '.') *c = ',';
    snprintf(dst, n, "%s %%", tmp);
}

void fmt_date(char *dst, size_t n, long t)
{
    if (t <= 0) { snprintf(dst, n, "n.d."); return; }
    struct tm tm;
    time_t tt = (time_t)t;
    gmtime_r(&tt, &tm);
    snprintf(dst, n, "%02d/%02d/%04d", tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900);
}

void fmt_date_court(char *dst, size_t n, long t)
{
    if (t <= 0) { snprintf(dst, n, "n.d."); return; }
    struct tm tm;
    time_t tt = (time_t)t;
    gmtime_r(&tt, &tm);
    snprintf(dst, n, "%02d/%02d", tm.tm_mday, tm.tm_mon + 1);
}

void fmt_heure(char *dst, size_t n, long t)
{
    if (t <= 0) { snprintf(dst, n, "--:--"); return; }
    struct tm tm;
    time_t tt = (time_t)t;
    gmtime_r(&tt, &tm);
    snprintf(dst, n, "%02d:%02d", tm.tm_hour, tm.tm_min);
}

void fmt_ago(char *dst, size_t n, long t, long now)
{
    if (t <= 0) { snprintf(dst, n, "n.d."); return; }
    long d = now - t;
    if (d < 0) d = 0;
    if (d < 45) snprintf(dst, n, "à l'instant");
    else if (d < 3600) snprintf(dst, n, "il y a %ld min", d / 60);
    else if (d < 86400) snprintf(dst, n, "il y a %ld h", d / 3600);
    else if (d < 86400L * 30) snprintf(dst, n, "il y a %ld j", d / 86400);
    else {
        char dt[16];
        fmt_date_court(dt, sizeof dt, t);
        snprintf(dst, n, "le %s", dt);
    }
}

long iso_epoch(const char *s)
{
    if (!s || strlen(s) < 10) return 0;
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    int a, mo, j, h = 0, mi = 0, sec = 0;
    if (sscanf(s, "%4d-%2d-%2d", &a, &mo, &j) != 3) return 0;
    if (strlen(s) >= 19) sscanf(s + 11, "%2d:%2d:%2d", &h, &mi, &sec);
    tm.tm_year = a - 1900;
    tm.tm_mon = mo - 1;
    tm.tm_mday = j;
    tm.tm_hour = h;
    tm.tm_min = mi;
    tm.tm_sec = sec;
    time_t t = timegm(&tm);
    /* décalage horaire éventuel en fin de chaîne : +HH:MM / -HH:MM */
    size_t l = strlen(s);
    if (l >= 6) {
        char signe = s[l - 6];
        if ((signe == '+' || signe == '-') && s[l - 3] == ':') {
            int oh = 0, om = 0;
            if (sscanf(s + l - 5, "%2d:%2d", &oh, &om) == 2) {
                long d = (long)oh * 3600 + om * 60;
                t += (signe == '+') ? -d : d;
            }
        }
    }
    return (long)t;
}

const char *os_nom(int os)
{
    switch (os) {
    case OS_WIN: return "WINDOWS";
    case OS_MAC: return "macOS";
    case OS_LIN: return "LINUX";
    }
    return "?";
}

const char *os_nom_court(int os)
{
    switch (os) {
    case OS_WIN: return "WIN";
    case OS_MAC: return "MAC";
    case OS_LIN: return "LNX";
    }
    return "?";
}

const char *sev_nom(float cvss)
{
    if (cvss <= 0) return "n.d.";
    if (cvss >= 9.0f) return "CRITIQUE";
    if (cvss >= 7.0f) return "ÉLEVÉE";
    if (cvss >= 4.0f) return "MOYENNE";
    return "FAIBLE";
}

void sev_couleur(float cvss, double *r, double *g, double *b)
{
    if (cvss >= 9.0f)      { *r = 1.00; *g = 0.31; *b = 0.42; }
    else if (cvss >= 7.0f) { *r = 1.00; *g = 0.62; *b = 0.26; }
    else if (cvss >= 4.0f) { *r = 1.00; *g = 0.82; *b = 0.40; }
    else if (cvss > 0)     { *r = 0.55; *g = 0.72; *b = 0.86; }
    else                   { *r = 0.45; *g = 0.52; *b = 0.62; }
}

coul_t sev_coul(float cvss)
{
    double r, g, b;
    sev_couleur(cvss, &r, &g, &b);
    return C(r, g, b, 1);
}
