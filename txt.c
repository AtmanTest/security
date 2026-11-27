/* txt.c — texte cairo avec cache de polices mises à l'échelle.
 *
 * cairo_show_text à taille constante coûte ~0,02 ms par chaîne une fois la
 * police mise en cache ; sans cache (taille changeante, cairo_select_font_face
 * à chaque appel) c'est dix fois plus cher, et une interface dense dépasse
 * alors le budget d'une image. Le cache est indexé par (famille, gras,
 * taille au quart de point).
 */
#include "security.h"

#include <math.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char famille[24];
    int  gras;
    cairo_font_face_t *face;
} entete_t;

typedef struct {
    cairo_font_face_t *face;
    int   taille4;
    cairo_scaled_font_t *sf;
} police_t;

/* Cache de largeur : mesurer une chaîne coûte ~0,02 ms avec cairo, mais une
 * carte en fait une dizaine (enveloppement), et 24 cartes à 24 images/s font
 * dix mille mesures par seconde. La clé est un hachage du contenu : les
 * tampons réutilisés ne peuvent pas renvoyer la largeur d'un autre texte. */
#define WC_N 4096
typedef struct { unsigned long h; cairo_scaled_font_t *sf; double w; int utilise; } wcache_t;
static wcache_t wcache[WC_N];

static unsigned long hache(const char *s)
{
    unsigned long h = 1469598103934665603UL;
    for (; *s; s++) { h ^= (unsigned char)*s; h *= 1099511628211UL; }
    return h;
}

static entete_t entetes[8];
static int      nentetes;
static police_t polices[96];
static int      npolices;

coul_t C(double r, double g, double b, double a) { coul_t c = { r, g, b, a }; return c; }

static cairo_font_face_t *face_pour(const char *famille, int gras)
{
    for (int i = 0; i < nentetes; i++)
        if (entetes[i].gras == gras && !strcmp(entetes[i].famille, famille))
            return entetes[i].face;

    cairo_font_face_t *f = cairo_toy_font_face_create(
        famille, CAIRO_FONT_SLANT_NORMAL,
        gras ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    if (nentetes < (int)(sizeof entetes / sizeof entetes[0])) {
        snprintf(entetes[nentetes].famille, sizeof entetes[nentetes].famille, "%s", famille);
        entetes[nentetes].gras = gras;
        entetes[nentetes].face = f;
        nentetes++;
    }
    return f;
}

static cairo_scaled_font_t *police_pour(const char *famille, double taille, int gras)
{
    int t4 = (int)(taille * 4 + 0.5);
    if (t4 < 4) t4 = 4;
    cairo_font_face_t *face = face_pour(famille, gras);

    for (int i = 0; i < npolices; i++)
        if (polices[i].face == face && polices[i].taille4 == t4)
            return polices[i].sf;

    cairo_matrix_t m;
    cairo_matrix_init_scale(&m, t4 / 4.0, t4 / 4.0);
    cairo_font_options_t *opt = cairo_font_options_create();
    cairo_font_options_set_antialias(opt, CAIRO_ANTIALIAS_GRAY);
    cairo_font_options_set_hint_style(opt, CAIRO_HINT_STYLE_NONE);
    cairo_font_options_set_hint_metrics(opt, CAIRO_HINT_METRICS_OFF);
    cairo_scaled_font_t *sf = cairo_scaled_font_create(face, &m, &m, opt);
    cairo_font_options_destroy(opt);

    if (npolices < (int)(sizeof polices / sizeof polices[0])) {
        polices[npolices].face = face;
        polices[npolices].taille4 = t4;
        polices[npolices].sf = sf;
        npolices++;
    }
    return sf;
}

static void poser(cairo_t *cr, const char *famille, double taille, int gras)
{
    cairo_set_scaled_font(cr, police_pour(famille, taille, gras));
}

double txt_l(cairo_t *cr, const char *fam, double taille, int gras, const char *s)
{
    if (!s || !*s) return 0;
    cairo_scaled_font_t *sf = police_pour(fam, taille, gras);
    unsigned long h = hache(s) ^ (unsigned long)(uintptr_t)sf;
    unsigned i = (unsigned)(h & (WC_N - 1));
    for (int essai = 0; essai < 8; essai++) {
        wcache_t *c = &wcache[(i + essai) & (WC_N - 1)];
        if (c->utilise && c->h == h && c->sf == sf && c->h) return c->w;
        if (!c->utilise) break;
    }
    cairo_text_extents_t e;
    cairo_set_scaled_font(cr, sf);
    cairo_text_extents(cr, s, &e);
    wcache_t *c = &wcache[i];
    for (int essai = 0; essai < 8 && c->utilise && !(c->h == h && c->sf == sf); essai++)
        c = &wcache[(i + essai + 1) & (WC_N - 1)];
    c->utilise = 1; c->h = h; c->sf = sf; c->w = e.x_advance;
    return e.x_advance;
}

void txt(cairo_t *cr, double x, double base, const char *fam, double taille,
         int gras, coul_t c, const char *s)
{
    if (!s || !*s) return;
    poser(cr, fam, taille, gras);
    cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a);
    cairo_move_to(cr, x, base);
    cairo_show_text(cr, s);
}

void txtf(cairo_t *cr, double x, double base, const char *fam, double taille,
          int gras, coul_t c, const char *fmt, ...)
{
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    utf8_nettoyer(b);
    txt(cr, x, base, fam, taille, gras, c, b);
}

void txt_fin(cairo_t *cr, double xd, double base, const char *fam, double taille,
             int gras, coul_t c, const char *s)
{
    txt(cr, xd - txt_l(cr, fam, taille, gras, s), base, fam, taille, gras, c, s);
}

void txt_finf(cairo_t *cr, double xd, double base, const char *fam, double taille,
              int gras, coul_t c, const char *fmt, ...)
{
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    utf8_nettoyer(b);
    txt_fin(cr, xd, base, fam, taille, gras, c, b);
}

/* Troncature avec points de suspension, sans jamais couper un glyphe UTF-8. */
void txt_e(cairo_t *cr, double x, double base, const char *fam, double taille,
           int gras, double maxw, coul_t c, const char *s)
{
    if (!s || !*s || maxw <= 2) return;
    double l = txt_l(cr, fam, taille, gras, s);
    if (l <= maxw) { txt(cr, x, base, fam, taille, gras, c, s); return; }

    static char b[512];
    copier_utf8(b, sizeof b, s);
    size_t n = strlen(b);

    /* estimation puis ajustement : deux ou trois mesures suffisent */
    for (int essai = 0; essai < 10 && n > 1; essai++) {
        double part = maxw / l;
        size_t k = (size_t)(n * part);
        if (k < 1) k = 1;
        if (k > n - 1) k = n - 1;
        b[k] = 0;
        /* recule au début d'un glyphe */
        while (k > 0 && ((unsigned char)b[k - 1] & 0xC0) == 0x80) b[--k] = 0;
        double l2 = txt_l(cr, fam, taille, gras, b);
        if (l2 <= maxw) {
            char fin[520];
            snprintf(fin, sizeof fin, "%s…", b);
            txt(cr, x, base, fam, taille, gras, c, fin);
            return;
        }
        l = l2 * 1.04;
        n = k;
    }
    /* dernier recours : une ellipse seule */
    txt(cr, x, base, fam, taille, gras, c, "…");
}

void txt_ef(cairo_t *cr, double x, double base, const char *fam, double taille,
            int gras, double maxw, coul_t c, const char *fmt, ...)
{
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    utf8_nettoyer(b);
    txt_e(cr, x, base, fam, taille, gras, maxw, c, b);
}
