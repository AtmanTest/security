/* rendu.c — le mur : fond en couches cuit une fois, puis contenu qui défile.
 *
 * Le chrome (dégradé, halos, trame, panneaux, filets, encoches) est cuit dans
 * une surface à la taille réelle et blitté 1:1 : à 24 images/s, redessiner des
 * dégradés radiaux plein cadre coûterait plus que tout le reste. Ne reste par
 * image que le texte, les barres de gravité et la marquise.
 */
#include "security.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SANS "DejaVu Sans"
#define MONO "DejaVu Sans Mono"

static const coul_t ACC   = { 0.22, 0.85, 1.00, 1.0 };
static const coul_t TXT   = { 0.92, 0.95, 1.00, 1.0 };
static const coul_t DIM   = { 0.58, 0.66, 0.77, 1.0 };
static const coul_t FAINT = { 0.37, 0.45, 0.56, 1.0 };
static const coul_t DANGER= { 1.00, 0.33, 0.44, 1.0 };
static const coul_t WARN  = { 1.00, 0.64, 0.27, 1.0 };
static const coul_t OKC   = { 0.26, 0.87, 0.62, 1.0 };

static cairo_surface_t *fond;
static int   fond_w, fond_h;
static double fond_u;

static double off_l[NL], off_h;
static double marquee_x;
static double t_glob;
static int sans = -1;   /* SECURITY_SANS : bissection du coût par bloc */
static int coupe;

/* zones cliquables, recalculées à chaque image */
typedef struct { double x, y, w, h; int os, idx; } zone_t;
static zone_t zones[96];
static int    nzones;

/* géométrie */
#define M      24.0
#define HDR_H  112.0
#define FOOT_H 96.0
#define CARD_H 96.0
#define CARD_G 10.0
#define HACK_H 82.0

static coul_t a2(coul_t c, double a) { c.a = a; return c; }


void rendu_taille_virtuelle(int W, int H, double *VW, double *VH, double *U)
{
    double u = H / 1080.0;
    if (u < 0.86) u = 0.86;
    if (u > 1.70) u = 1.70;
    *U = u;
    *VW = W / u;
    *VH = H / u;
}

/* ------------------------------------------------------------------ */
static void rr(cairo_t *cr, double x, double y, double w, double h, double r)
{
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

typedef struct { double rw, x_r, lw, voie_w; int compact; } dispo_t;

/* Une seule disposition sert au fond cuit et au contenu : deux calculs séparés
 * donnent des cadres qui ne sont plus sous les cartes (vu en 498 px de large). */
static dispo_t disposition(double VW)
{
    dispo_t d;
    d.rw = VW * 0.232;
    if (d.rw < 300) d.rw = 300;
    if (d.rw > 470) d.rw = 470;
    if (VW - M - d.rw - 16 < 3 * 300) d.rw = 0;
    d.x_r = VW - M - d.rw;
    d.lw = (d.rw > 0 ? d.x_r - 16 : VW - M) - M;
    d.voie_w = (d.lw - 2 * 16) / 3;
    d.compact = VW < 780;
    return d;
}

static void panneau(cairo_t *cr, double x, double y, double w, double h)
{
    rr(cr, x, y, w, h, 10);
    cairo_set_source_rgba(cr, 0.78, 0.88, 1.0, 0.030);
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0.85, 0.93, 1.0, 0.065);
    cairo_stroke(cr);
}

static void encoches(cairo_t *cr, double x, double y, double w, double h)
{
    double l = 9;
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, ACC.r, ACC.g, ACC.b, 0.30);
    cairo_move_to(cr, x, y + l);      cairo_line_to(cr, x, y);       cairo_line_to(cr, x + l, y);
    cairo_move_to(cr, x + w - l, y);  cairo_line_to(cr, x + w, y);   cairo_line_to(cr, x + w, y + l);
    cairo_move_to(cr, x + w, y + h - l); cairo_line_to(cr, x + w, y + h); cairo_line_to(cr, x + w - l, y + h);
    cairo_move_to(cr, x + l, y + h);  cairo_line_to(cr, x, y + h);   cairo_line_to(cr, x, y + h - l);
    cairo_stroke(cr);
}

static void tete_accent(cairo_t *cr, double x, double y, double w, double alpha)
{
    cairo_pattern_t *g = cairo_pattern_create_linear(x, 0, x + w, 0);
    cairo_pattern_add_color_stop_rgba(g, 0.0, ACC.r, ACC.g, ACC.b, alpha);
    cairo_pattern_add_color_stop_rgba(g, 0.55, ACC.r, ACC.g, ACC.b, alpha * 0.45);
    cairo_pattern_add_color_stop_rgba(g, 1.0, ACC.r, ACC.g, ACC.b, 0);
    cairo_set_source(cr, g);
    cairo_rectangle(cr, x, y, w, 1.4);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
}

/* ------------------------------------------------------------------ */
/* Fond cuit une fois par taille.                                      */
/* ------------------------------------------------------------------ */
static void cuire_fond(int W, int H, double U, double VW, double VH)
{
    if (fond) cairo_surface_destroy(fond);
    fond = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H);
    cairo_t *cr = cairo_create(fond);
    cairo_scale(cr, U, U);

    /* nuit profonde */
    cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, VW * 0.35, VH);
    cairo_pattern_add_color_stop_rgb(g, 0.0, 0.043, 0.063, 0.098);
    cairo_pattern_add_color_stop_rgb(g, 0.45, 0.030, 0.044, 0.072);
    cairo_pattern_add_color_stop_rgb(g, 1.0, 0.016, 0.024, 0.042);
    cairo_set_source(cr, g);
    cairo_paint(cr);
    cairo_pattern_destroy(g);

    /* halos */
    cairo_pattern_t *h1 = cairo_pattern_create_radial(VW * 0.12, VH * 0.02, 0,
                                                     VW * 0.12, VH * 0.02, VW * 0.55);
    cairo_pattern_add_color_stop_rgba(h1, 0.0, ACC.r, ACC.g, ACC.b, 0.10);
    cairo_pattern_add_color_stop_rgba(h1, 0.45, ACC.r, ACC.g, ACC.b, 0.035);
    cairo_pattern_add_color_stop_rgba(h1, 1.0, 0, 0, 0, 0);
    cairo_set_source(cr, h1);
    cairo_paint(cr);
    cairo_pattern_destroy(h1);

    cairo_pattern_t *h2 = cairo_pattern_create_radial(VW * 0.95, VH * 0.98, 0,
                                                     VW * 0.95, VH * 0.98, VW * 0.5);
    cairo_pattern_add_color_stop_rgba(h2, 0.0, 0.42, 0.32, 0.95, 0.09);
    cairo_pattern_add_color_stop_rgba(h2, 1.0, 0, 0, 0, 0);
    cairo_set_source(cr, h2);
    cairo_paint(cr);
    cairo_pattern_destroy(h2);

    /* trame */
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0.75, 0.86, 1.0, 0.020);
    cairo_new_path(cr);
    for (double x = M; x < VW; x += 64) { cairo_move_to(cr, x, HDR_H); cairo_line_to(cr, x, VH - 8); }
    for (double y = HDR_H; y < VH; y += 64) { cairo_move_to(cr, 8, y); cairo_line_to(cr, VW - 8, y); }
    cairo_stroke(cr);

    /* faisceau rasant */
    cairo_save(cr);
    cairo_rectangle(cr, 0, 0, VW, HDR_H + 40);
    cairo_clip(cr);
    cairo_pattern_t *fb = cairo_pattern_create_linear(VW * 0.45, 0, VW, HDR_H);
    cairo_pattern_add_color_stop_rgba(fb, 0.0, ACC.r, ACC.g, ACC.b, 0);
    cairo_pattern_add_color_stop_rgba(fb, 0.6, ACC.r, ACC.g, ACC.b, 0.06);
    cairo_pattern_add_color_stop_rgba(fb, 1.0, ACC.r, ACC.g, ACC.b, 0);
    cairo_set_source(cr, fb);
    cairo_paint(cr);
    cairo_pattern_destroy(fb);
    cairo_restore(cr);

    /* grain, deux passes de rectangles 1 px */
    srand(7);
    for (int passe = 0; passe < 2; passe++) {
        cairo_set_source_rgba(cr, 1, 1, 1, passe ? 0.016 : 0.010);
        for (int i = 0; i < 2600; i++) {
            double x = (double)(rand() % (int)VW);
            double y = (double)(rand() % (int)VH);
            cairo_rectangle(cr, x, y, 1, 1);
        }
        cairo_fill(cr);
    }

    /* vignette */
    cairo_pattern_t *v = cairo_pattern_create_radial(VW / 2, VH / 2, VH * 0.35,
                                                     VW / 2, VH / 2, VH * 1.05);
    cairo_pattern_add_color_stop_rgba(v, 0.0, 0, 0, 0, 0);
    cairo_pattern_add_color_stop_rgba(v, 1.0, 0, 0, 0, 0.45);
    cairo_set_source(cr, v);
    cairo_paint(cr);
    cairo_pattern_destroy(v);

    /* panneaux */
    dispo_t d = disposition(VW);
    double top = HDR_H, bot = VH - FOOT_H;

    double cols[4];
    int ncol = 0;
    if (d.compact) { cols[ncol++] = M; }
    else {
        for (int i = 0; i < 3; i++) cols[ncol++] = M + i * (d.voie_w + 16);
        if (d.rw > 0) cols[ncol++] = d.x_r;
    }
    for (int i = 0; i < ncol; i++) {
        double x = cols[i];
        double w = d.compact ? VW - 2 * M : (i < 3 ? d.voie_w : d.rw);
        panneau(cr, x, top, w, bot - top);
        encoches(cr, x + 0.5, top + 0.5, w - 1, bot - top - 1);
        tete_accent(cr, x + 12, top - 0.5, w - 24, i < 3 ? 0.75 : 0.55);
        cairo_set_source_rgba(cr, 0.6, 0.8, 1.0, 0.022);
        cairo_rectangle(cr, x + 1, top + 1, w - 2, 58);
        cairo_fill(cr);
        cairo_set_source_rgba(cr, 0.8, 0.9, 1.0, 0.05);
        cairo_rectangle(cr, x + 1, top + 59, w - 2, 1);
        cairo_fill(cr);
    }

    /* bandes de pied */
    double fy = VH - FOOT_H + 6;
    panneau(cr, M, fy, VW - 2 * M, 40);
    tete_accent(cr, M + 12, fy - 0.5, 220, 0.5);

    cairo_destroy(cr);
    cairo_surface_flush(fond);
    fond_w = W; fond_h = H; fond_u = U;
}

void rendu_fond_invalider(void)
{
    if (fond) { cairo_surface_destroy(fond); fond = NULL; }
}

/* ------------------------------------------------------------------ */
/* Texte enrichi                                                       */
/* ------------------------------------------------------------------ */

/* Découpe en lignes mesurées ; renvoie le nombre de lignes posées. */
static int envelopper(cairo_t *cr, double x, double y, const char *fam, double taille,
                      int gras, double maxw, int maxl, double inter, coul_t c,
                      const char *s, int ellipse)
{
    if (!s || !*s || maxl <= 0) return 0;
    char mot[256];
    char ligne[512] = "";
    double lw = 0;
    int n = 0;
    const char *p = s;

    while (*p && n < maxl) {
        while (*p == ' ') p++;
        size_t k = 0;
        while (p[k] && p[k] != ' ' && k < sizeof mot - 1) { mot[k] = p[k]; k++; }
        mot[k] = 0;
        p += k;
        if (!mot[0]) break;

        char essai[512];
        snprintf(essai, sizeof essai, "%s%s%s", ligne, ligne[0] ? " " : "", mot);
        double w = txt_l(cr, fam, taille, gras, essai);
        if (w > maxw && ligne[0]) {
            txt(cr, x, y + n * inter, fam, taille, gras, c, ligne);
            n++;
            if (n >= maxl) break;
            snprintf(ligne, sizeof ligne, "%s", mot);
            lw = txt_l(cr, fam, taille, gras, mot);
        } else {
            snprintf(ligne, sizeof ligne, "%s", essai);
            lw = w;
        }
        /* un mot seul plus large que la colonne est coupé proprement */
        while (lw > maxw && strlen(ligne) > 1 && n < maxl) {
            size_t l = strlen(ligne);
            while (l > 1 && ((unsigned char)ligne[l - 1] & 0xC0) == 0x80) l--;
            ligne[l - 1] = 0;
            txt_e(cr, x, y + n * inter, fam, taille, gras, maxw, c, ligne);
            n++;
            if (n >= maxl) { ligne[0] = 0; break; }
            ligne[0] = 0;
            lw = 0;
        }
    }
    if (n < maxl && ligne[0]) {
        if (ellipse && *p) {
            txt_e(cr, x, y + n * inter, fam, taille, gras, maxw, c, ligne);
        } else {
            txt(cr, x, y + n * inter, fam, taille, gras, c, ligne);
        }
        n++;
    }
    return n;
}

static double puce(cairo_t *cr, double x, double y, const char *texte, coul_t teinte)
{
    double l = txt_l(cr, SANS, 6.6, 1, texte);
    double w = l + 10, h = 13;
    cairo_set_source_rgba(cr, teinte.r, teinte.g, teinte.b, 0.18);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, teinte.r, teinte.g, teinte.b, 0.55);
    cairo_rectangle(cr, x, y, w, 1);
    cairo_fill(cr);
    txt(cr, x + 5, y + 9.6, SANS, 6.6, 1, teinte, texte);
    return w;
}

/* ------------------------------------------------------------------ */
/* En-tête                                                            */
/* ------------------------------------------------------------------ */
static void logo(cairo_t *cr, double x, double y, double s)
{
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_new_path(cr);
    cairo_move_to(cr, 0, -s * 0.5);
    cairo_line_to(cr, s * 0.46, -s * 0.22);
    cairo_line_to(cr, s * 0.46, s * 0.14);
    cairo_line_to(cr, 0, s * 0.52);
    cairo_line_to(cr, -s * 0.46, s * 0.14);
    cairo_line_to(cr, -s * 0.46, -s * 0.22);
    cairo_close_path(cr);
    cairo_set_source_rgba(cr, ACC.r, ACC.g, ACC.b, 0.10);
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 1.3);
    cairo_set_source_rgba(cr, ACC.r, ACC.g, ACC.b, 0.85);
    cairo_stroke(cr);

    cairo_set_source_rgba(cr, ACC.r, ACC.g, ACC.b, 0.9);
    cairo_set_line_width(cr, 1.6);
    cairo_move_to(cr, -s * 0.16, s * 0.10);
    cairo_line_to(cr, -s * 0.16, -s * 0.02);
    cairo_line_to(cr, 0, -s * 0.14);
    cairo_line_to(cr, s * 0.16, -s * 0.02);
    cairo_line_to(cr, s * 0.16, s * 0.10);
    cairo_stroke(cr);
    cairo_arc(cr, 0, s * 0.20, s * 0.055, 0, 2 * M_PI);
    cairo_fill(cr);
    cairo_restore(cr);
}

static void entete(cairo_t *cr, const modele_t *m, double VW, double t)
{
    logo(cr, M + 22, 44, 40);
    txt(cr, M + 50, 52, SANS, 23, 1, TXT, "SECURITY");
    txtf(cr, M + 51, 68, SANS, 7.6, 0, a2(FAINT, 1), "MUR DE VEILLE · v%s", APP_VERSION);

    int etroit = VW < 1320;
    /* filet de séparation */
    cairo_set_source_rgba(cr, 0.85, 0.93, 1.0, 0.08);
    cairo_rectangle(cr, M + 228, 22, 1, 62);
    cairo_fill(cr);

    long now = (long)t;
    char ago1[48], ago2[48];
    fmt_ago(ago1, sizeof ago1, m->maj_failles, now);
    fmt_ago(ago2, sizeof ago2, m->maj_hacks, now);
    double batt = 0.5 + 0.5 * sin(t * 2.4);
    cairo_arc(cr, M + 246, 32, 3.4, 0, 2 * M_PI);
    cairo_set_source_rgba(cr, m->live ? OKC.r : WARN.r, m->live ? OKC.g : WARN.g,
                          m->live ? OKC.b : WARN.b, m->live ? 0.35 + 0.6 * batt : 0.9);
    cairo_fill(cr);
    txtf(cr, M + 255, 35.5, SANS, 7.6, 1, a2(DIM, 1), "%s", m->live ? "FLUX ACTIF" : "CACHE LOCAL");
    txtf(cr, M + 255, 49, SANS, 7.0, 0, a2(FAINT, 1), "failles %s", ago1);
    txtf(cr, M + 255, 61, SANS, 7.0, 0, a2(FAINT, 1), "fuites %s", ago2);

    if (VW < 1000) {
        long cve0 = 0;
        for (int i = 0; i < NL; i++) cve0 += m->recentes[i];
        char n1[24], n2[24];
        fmt_nombre(n1, sizeof n1, m->kev_total);
        fmt_nombre(n2, sizeof n2, cve0);
        txt_fin(cr, VW - M - 6, 34, SANS, 18, 1, ACC, n1);
        txt_fin(cr, VW - M - 6, 48, SANS, 6.4, 0, a2(FAINT, 1), "exploitées");
        txt_fin(cr, VW - M - 110, 34, SANS, 18, 1, TXT, n2);
        txt_fin(cr, VW - M - 110, 48, SANS, 6.4, 0, a2(FAINT, 1), "CVE 30 j");
        cairo_set_source_rgba(cr, 0.8, 0.9, 1.0, 0.06);
        cairo_rectangle(cr, M, HDR_H - 0.5, VW - 2 * M, 1);
        cairo_fill(cr);
        return;
    }

    /* répartition par gravité, toutes voies */
    int dist[4] = { 0, 0, 0, 0 };
    int total = 0, sans = 0;
    for (int os = 0; os < NL; os++)
        for (int i = 0; i < m->n[os]; i++) {
            float cv = m->f[os][i].cvss;
            total++;
            if (cv >= 9) dist[0]++;
            else if (cv >= 7) dist[1]++;
            else if (cv >= 4) dist[2]++;
            else if (cv > 0) dist[3]++;
            else sans++;
        }
    int dmax = 1;
    for (int i = 0; i < 4; i++) if (dist[i] > dmax) dmax = dist[i];

    double rx = M + 430;
    txtf(cr, rx, 26, SANS, 6.6, 1, a2(FAINT, 1), "RÉPARTITION · %d FAILLES", total);
    static const char *noms[4] = { "CRITIQUE", "ÉLEVÉE", "MOYENNE", "FAIBLE" };
    double teintes[5][3] = { { 1.00, 0.31, 0.42 }, { 1.00, 0.62, 0.26 },
                             { 1.00, 0.82, 0.40 }, { 0.55, 0.72, 0.86 } };
    for (int i = 0; i < 4; i++) {
        double yy = 39 + i * 13.5;
        txt(cr, rx, yy + 5.5, SANS, 6.2, 0, a2(DIM, 0.9), noms[i]);
        double xb = rx + 64;
        cairo_set_source_rgba(cr, 1, 1, 1, 0.06);
        cairo_rectangle(cr, xb, yy, 104, 6);
        cairo_fill(cr);
        double fw = dist[i] > 0 ? 104.0 * dist[i] / dmax : 0;
        if (fw < 2 && dist[i] > 0) fw = 2;
        cairo_set_source_rgba(cr, teintes[i][0], teintes[i][1], teintes[i][2], 0.85);
        cairo_rectangle(cr, xb, yy, fw, 6);
        cairo_fill(cr);
        txtf(cr, xb + 110, yy + 5.5, MONO, 6.6, 0, a2(DIM, 0.95), "%d", dist[i]);
    }
    txtf(cr, rx, 103, SANS, 6.2, 0, a2(FAINT, 1), "%d failles suivies · %d sans note", total, sans);

    /* état des quatre sources, avec leur fraîcheur */
    double sx = rx + 250;
    if (etroit) goto compteurs;
    txt(cr, sx, 26, SANS, 6.6, 1, a2(FAINT, 1), "SYNCHRONISATION");
    static const char *snoms[4] = { "CISA KEV", "NIST NVD", "FIRST EPSS", "ransomware.live" };
    char sage[4][40];
    fmt_ago(sage[0], sizeof sage[0], m->maj_failles, now);
    fmt_ago(sage[1], sizeof sage[1], m->maj_failles, now);
    fmt_ago(sage[2], sizeof sage[2], m->maj_epss, now);
    fmt_ago(sage[3], sizeof sage[3], m->maj_hacks, now);
    for (int i = 0; i < 4; i++) {
        long ts = i == 0 || i == 1 ? m->maj_failles : i == 2 ? m->maj_epss : m->maj_hacks;
        double age = ts > 0 ? (now - ts) / 60.0 : 9999;
        coul_t et = age < 15 ? OKC : age < 90 ? WARN : DANGER;
        double yy = 42 + i * 15;
        txt(cr, sx, yy, SANS, 6.6, 0, a2(DIM, 0.9), snoms[i]);
        txtf(cr, sx + 92, yy, SANS, 6.6, 0, a2(FAINT, 1), "%s", ts ? sage[i] : "jamais");
        cairo_arc(cr, sx + 152, yy - 2.2, 2.2, 0, 2 * M_PI);
        cairo_set_source_rgba(cr, et.r, et.g, et.b, 0.85);
        cairo_fill(cr);
    }
    (void)dmax;

compteurs:
    ;
    /* compteurs */
    long cve = 0;
    for (int i = 0; i < NL; i++) cve += m->recentes[i];
    char b1[24], b2[24], b3[24], b4[24];
    fmt_nombre(b1, sizeof b1, m->kev_total);
    fmt_nombre(b2, sizeof b2, cve);
    fmt_nombre(b3, sizeof b3, m->attaques_24h);
    fmt_nombre(b4, sizeof b4, m->nh);
    const char *val[4] = { b1, b2, b3, b4 };
    const char *lab[4] = { "FAILLES EXPLOITÉES", "CVE 30 JOURS", "ATTAQUES 24 H", "VICTIMES · PAGE" };
    char sous[4][48];
    snprintf(sous[0], 48, "CISA KEV · +%d aujourd'hui", m->kev_ajout_auj);
    snprintf(sous[1], 48, "NVD · Windows, macOS, Linux");
    snprintf(sous[2], 48, "fuites publiées · 24 h");
    snprintf(sous[3], 48, "ransomware.live · page 1");
    coul_t teinte[4] = { ACC, TXT, DANGER, DIM };

    double x0 = VW - M - 96 - 4 * 118;
    if (etroit) x0 += 236;
    for (int i = 0; i < 4; i++) {
        double x = x0 + i * 118;
        txt(cr, x, 26, SANS, 6.5, 1, a2(FAINT, 1), lab[i]);
        txt(cr, x, 54, SANS, 21, 1, i == 2 && m->attaques_24h > 0 ? DANGER : teinte[i], val[i]);
        txt_e(cr, x, 68, SANS, 6.4, 0, 114, a2(FAINT, 1), sous[i]);
        cairo_set_source_rgba(cr, teinte[i].r, teinte[i].g, teinte[i].b, 0.35);
        cairo_rectangle(cr, x, 76, 34, 1.2);
        cairo_fill(cr);
    }

    char hh[16], dd[24];
    fmt_heure(hh, sizeof hh, (long)time(NULL));
    fmt_date(dd, sizeof dd, (long)time(NULL));
    txt_fin(cr, VW - M - 6, 44, MONO, 19, 0, a2(TXT, 0.95), hh);
    char ddu[32];
    snprintf(ddu, sizeof ddu, "%s UTC", dd);
    txt_fin(cr, VW - M - 6, 58, SANS, 6.8, 0, a2(FAINT, 1), ddu);

    cairo_set_source_rgba(cr, 0.8, 0.9, 1.0, 0.06);
    cairo_rectangle(cr, M, HDR_H - 0.5, VW - 2 * M, 1);
    cairo_fill(cr);
    tete_accent(cr, M, HDR_H - 0.5, 300, 0.35);
}

/* ------------------------------------------------------------------ */
/* Cartes de faille                                                    */
/* ------------------------------------------------------------------ */
static void carte(cairo_t *cr, double x, double y, double w, const faille_t *f,
                  double t, int focus)
{
    const double h = CARD_H;
    double sr, sg, sb;
    sev_couleur(f->cvss, &sr, &sg, &sb);
    if (f->cvss <= 0 && f->kev) { sr = DANGER.r; sg = DANGER.g; sb = DANGER.b; }

    rr(cr, x, y, w, h, 7);
    cairo_set_source_rgba(cr, 0.85, 0.92, 1.0, f->nouvelle ? 0.052 : 0.026);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 0.9, 0.95, 1.0, f->nouvelle ? 0.17 : 0.065);
    cairo_rectangle(cr, x + 7, y, w - 14, 1);
    cairo_fill(cr);

    cairo_set_source_rgba(cr, sr, sg, sb, 0.9);
    cairo_rectangle(cr, x + 1, y + 8, 2.4, h - 16);
    cairo_fill(cr);
    if (coupe & 128) return;

    txt(cr, x + 13, y + 19, MONO, 9.6, 0, a2(ACC, 0.95), f->id);

    char sc[8];
    snprintf(sc, sizeof sc, "%d", f->score);
    double sw = txt_l(cr, MONO, 14, 1, sc);
    cairo_set_source_rgba(cr, sr, sg, sb, 0.15);
    cairo_rectangle(cr, x + w - sw - 20, y + 7, sw + 14, 18);
    cairo_fill(cr);
    txt(cr, x + w - sw - 13, y + 20.5, MONO, 14, 1, C(sr, sg, sb, 1), sc);

    envelopper(cr, x + 13, y + 37, SANS, focus ? 12.4 : 10.8, 0, w - 26, 2,
               focus ? 17 : 14.2, a2(TXT, 0.94), f->titre, 1);

    char meta[128];
    if (f->editeur[0] && f->produit[0]) snprintf(meta, sizeof meta, "%s · %s", f->editeur, f->produit);
    else if (f->editeur[0]) snprintf(meta, sizeof meta, "%s", f->editeur);
    else snprintf(meta, sizeof meta, "éditeur non publié");

    double droit = x + w - 12;
    if (f->epss > 0) {
        char ep[24], lab[40];
        fmt_pct(ep, sizeof ep, f->epss);
        snprintf(lab, sizeof lab, "EPSS %s", ep);
        droit -= txt_l(cr, SANS, 7.0, 0, lab) + 10;
        txt(cr, droit + 10, y + 70, SANS, 7.0, 0, a2(DIM, 0.8), lab);
    }
    txt_e(cr, x + 13, y + 70, SANS, 7.4, 0, droit - x - 16, a2(DIM, 0.92), meta);

    /* bas de carte : gravité + CVSS à gauche, marques à droite */
    char cv[64];
    if (f->cvss > 0) {
        snprintf(cv, sizeof cv, "%s · CVSS %.1f", sev_nom(f->cvss), f->cvss);
        for (char *c = cv; *c; c++) if (*c == '.') *c = ',';
    } else if (f->kev) {
        char dd[16];
        fmt_date_court(dd, sizeof dd, f->ajoute);
        snprintf(cv, sizeof cv, "EXPLOITÉE · KEV %s", f->ajoute ? dd : "n.d.");
    } else snprintf(cv, sizeof cv, "GRAVITÉ n.d. · aucun score CVSS");
    txt(cr, x + 13, y + h - 8, SANS, 6.6, 1, C(sr, sg, sb, 0.92), cv);

    double dx = x + w - 12;
    if (f->nouvelle) {
        double l = txt_l(cr, SANS, 6.6, 1, "NOUVEAU") + 10;
        puce(cr, dx - l, y + h - 21, "NOUVEAU", ACC);
        dx -= l + 4;
    }
    if (f->ransom) {
        double l = txt_l(cr, SANS, 6.6, 1, "RANÇON") + 10;
        puce(cr, dx - l, y + h - 21, "RANÇON", WARN);
        dx -= l + 4;
    }
    if (f->kev) {
        double l = txt_l(cr, SANS, 6.6, 1, "EXPLOITÉE") + 10;
        puce(cr, dx - l, y + h - 21, "EXPLOITÉE", DANGER);
        dx -= l + 4;
    }
    (void)t;
    (void)focus;
}

static void carte_detail(cairo_t *cr, double x, double y, double w, const faille_t *f)
{
    const double h = 132;
    double sr, sg, sb;
    sev_couleur(f->cvss, &sr, &sg, &sb);
    if (f->cvss <= 0 && f->kev) { sr = DANGER.r; sg = DANGER.g; sb = DANGER.b; }

    rr(cr, x, y, w, h, 8);
    cairo_set_source_rgba(cr, 0.85, 0.92, 1.0, f->nouvelle ? 0.055 : 0.028);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 0.9, 0.95, 1.0, f->nouvelle ? 0.18 : 0.07);
    cairo_rectangle(cr, x + 8, y, w - 16, 1);
    cairo_fill(cr);

    cairo_set_source_rgba(cr, sr, sg, sb, 0.95);
    rr(cr, x + 1, y + 10, 2.6, h - 20, 1.3);
    cairo_fill(cr);

    txt(cr, x + 18, y + 24, MONO, 11.5, 0, a2(ACC, 0.95), f->id);

    char sc[8];
    snprintf(sc, sizeof sc, "%d", f->score);
    txt_fin(cr, x + w - 20, y + 38, MONO, 26, 1, C(sr, sg, sb, 1), sc);
    txt_fin(cr, x + w - 20, y + 52, SANS, 6.4, 1, a2(FAINT, 1), "PRIORITÉ / 100");

    envelopper(cr, x + 18, y + 50, SANS, 14.0, 0, w - 170, 2, 18.5, a2(TXT, 0.95), f->titre, 1);
    envelopper(cr, x + 18, y + 92, SANS, 8.6, 0, w - 170, 2, 12.0, a2(DIM, 0.88), f->detail, 1);

    char meta[128];
    if (f->editeur[0] && f->produit[0]) snprintf(meta, sizeof meta, "%s · %s", f->editeur, f->produit);
    else snprintf(meta, sizeof meta, "%s", f->editeur[0] ? f->editeur : "éditeur non publié");
    txt_e(cr, x + 18, y + h - 10, SANS, 8.0, 0, w - 380, a2(DIM, 0.9), meta);

    char cv[64];
    if (f->cvss > 0) {
        snprintf(cv, sizeof cv, "%s · CVSS %.1f", sev_nom(f->cvss), f->cvss);
        for (char *c = cv; *c; c++) if (*c == '.') *c = ',';
    } else if (f->kev) {
        char dd[16];
        fmt_date_court(dd, sizeof dd, f->ajoute);
        snprintf(cv, sizeof cv, "EXPLOITÉE · KEV %s", f->ajoute ? dd : "n.d.");
    } else snprintf(cv, sizeof cv, "GRAVITÉ n.d.");
    txt(cr, x + 18, y + h - 24, SANS, 7.2, 1, C(sr, sg, sb, 0.92), cv);

    if (f->epss > 0) {
        char ep[24], lab[48];
        fmt_pct(ep, sizeof ep, f->epss);
        snprintf(lab, sizeof lab, "EPSS %s", ep);
        txt_fin(cr, x + w - 240, y + h - 10, SANS, 7.6, 0, a2(DIM, 0.85), lab);
    }

    double dx = x + w - 20;
    if (f->nouvelle) {
        double l = txt_l(cr, SANS, 6.8, 1, "NOUVEAU") + 12;
        puce(cr, dx - l, y + h - 34, "NOUVEAU", ACC);
        dx -= l + 5;
    }
    if (f->ransom) {
        double l = txt_l(cr, SANS, 6.8, 1, "RANÇON") + 12;
        puce(cr, dx - l, y + h - 34, "RANÇON", WARN);
        dx -= l + 5;
    }
    if (f->kev) {
        double l = txt_l(cr, SANS, 6.8, 1, "EXPLOITÉE") + 12;
        puce(cr, dx - l, y + h - 34, "EXPLOITÉE", DANGER);
        dx -= l + 5;
    }
}

static void dessiner_voie(cairo_t *cr, const modele_t *m, int os, double x, double y,
                          double w, double h, int focus)
{
    double ch = focus ? 132.0 : CARD_H;
    double pas = ch + (focus ? 12.0 : CARD_G);
    double dispo_h = h - 66;

    txt(cr, x + 14, y + 26, SANS, 12.6, 1, a2(TXT, 0.97), os_nom(os));
    const char *sous = os == OS_WIN ? "écosystème Microsoft"
                     : os == OS_MAC ? "écosystème Apple" : "noyau & distributions";
    txt(cr, x + 14, y + 42, SANS, 7.4, 0, a2(FAINT, 1), sous);

    int kev = 0, crit = 0;
    for (int i = 0; i < m->n[os]; i++) { kev += m->f[os][i].kev; if (m->f[os][i].cvss >= 9) crit++; }
    if (focus)
        txtf(cr, x + 14, y + 56, SANS, 7.0, 0, a2(FAINT, 1),
             "%d failles dans cette voie · triées par priorité calculée · cliquez pour la fiche",
             m->n[os]);
    char n1[24], n2[24], n3[24];
    fmt_nombre(n1, sizeof n1, kev);
    fmt_nombre(n2, sizeof n2, m->recentes[os]);
    fmt_nombre(n3, sizeof n3, crit);

    double dx = x + w - 14;
    double lg = txt_l(cr, SANS, 6.8, 0, "exploitées");
    txt(cr, dx - lg, y + 26, SANS, 6.8, 0, a2(FAINT, 1), "exploitées");
    txt_fin(cr, dx - lg - 5, y + 26, SANS, 9.0, 1, a2(DANGER, 0.95), n1);

    char bas[80];
    snprintf(bas, sizeof bas, "%s publiées · %s critiques", n2, n3);
    txt_fin(cr, dx, y + 42, SANS, 6.8, 0, a2(FAINT, 1), bas);

    double zone_y = y + 64;
    cairo_save(cr);
    cairo_rectangle(cr, x + 1, zone_y, w - 2, dispo_h);
    cairo_clip(cr);

    int n = m->n[os];
    if (!n) {
        txt(cr, x + 16, zone_y + 40, SANS, 9.5, 0, a2(FAINT, 1), "aucune faille chargée");
        txt(cr, x + 16, zone_y + 56, SANS, 7.6, 0, a2(FAINT, 0.85), "synchronisation en cours…");
    } else {
        double contenu = n * pas;
        double o = off_l[os];
        if (contenu > dispo_h) o = fmod(o, contenu);
        else o = 0;
        int i0 = (int)(o / pas);
        double yy = zone_y + 4 - fmod(o, pas);
        int maxk = n + (int)(dispo_h / pas) + 2;
        for (int k = 0; k < maxk && yy < zone_y + dispo_h; k++) {
            int idx = (i0 + k) % n;
            if (yy + ch > zone_y) {
                if (!(coupe & 64)) {
                    if (focus) carte_detail(cr, x + 10, yy, w - 20, &m->f[os][idx]);
                    else carte(cr, x + 8, yy, w - 16, &m->f[os][idx], t_glob, focus);
                }
                if (nzones < (int)(sizeof zones / sizeof zones[0]) &&
                    yy + ch > zone_y && yy < zone_y + dispo_h) {
                    zones[nzones].x = x + 8; zones[nzones].y = yy;
                    zones[nzones].w = w - 16; zones[nzones].h = ch;
                    zones[nzones].os = os; zones[nzones].idx = idx;
                    nzones++;
                }
            }
            yy += pas;
        }
    }
    cairo_restore(cr);

    if (coupe & 32) return;
    cairo_pattern_t *g = cairo_pattern_create_linear(0, zone_y, 0, zone_y + 26);
    cairo_pattern_add_color_stop_rgba(g, 0, 0.02, 0.03, 0.05, 0.85);
    cairo_pattern_add_color_stop_rgba(g, 1, 0.02, 0.03, 0.05, 0);
    cairo_set_source(cr, g);
    cairo_rectangle(cr, x + 1, zone_y, w - 2, 26);
    cairo_fill(cr);
    cairo_pattern_destroy(g);

    g = cairo_pattern_create_linear(0, zone_y + dispo_h - 30, 0, zone_y + dispo_h);
    cairo_pattern_add_color_stop_rgba(g, 0, 0.02, 0.03, 0.05, 0);
    cairo_pattern_add_color_stop_rgba(g, 1, 0.02, 0.03, 0.05, 0.90);
    cairo_set_source(cr, g);
    cairo_rectangle(cr, x + 1, zone_y + dispo_h - 30, w - 2, 30);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
}

/* ------------------------------------------------------------------ */
/* Hacks en cours                                                      */
/* ------------------------------------------------------------------ */
static void dessiner_hacks(cairo_t *cr, const modele_t *m, double x, double y, double w,
                           double h, long now, int focus)
{
    double zone_y = y + 64;
    double dispo = h - 66;
    double pas = HACK_H + 8;

    txt(cr, x + 14, y + 26, SANS, 12.6, 1, a2(TXT, 0.97), "HACKS EN COURS");
    txt(cr, x + 14, y + 42, SANS, 7.4, 0, a2(FAINT, 1), "fuites publiées · ransomware.live");

    char n1[24];
    fmt_nombre(n1, sizeof n1, m->attaques_24h);
    txt_fin(cr, x + w - 14, y + 26, SANS, 7.4, 1, a2(DANGER, 0.95), n1);
    txt_fin(cr, x + w - 14 - txt_l(cr, SANS, 7.4, 1, n1) - 4, y + 26, SANS, 7.0, 0, a2(FAINT, 1), "en 24 h");

    cairo_save(cr);
    cairo_rectangle(cr, x + 1, zone_y, w - 2, dispo);
    cairo_clip(cr);

    int n = m->nh;
    if (!n) {
        txt(cr, x + 16, zone_y + 40, SANS, 9.5, 0, a2(FAINT, 1), "aucune attaque chargée");
    } else {
        double contenu = n * pas;
        double o = off_h;
        if (contenu > dispo) o = fmod(o, contenu);
        else o = 0;
        int i0 = (int)(o / pas);
        double yy = zone_y + 4 - fmod(o, pas);
        int maxk = n + (int)(dispo / pas) + 2;
        for (int k = 0; k < maxk && yy < zone_y + dispo; k++) {
            const hack_t *hk = &m->h[(i0 + k) % n];
            if (yy + HACK_H > zone_y) {
                int recent = now - hk->t < 7200;
                rr(cr, x + 8, yy, w - 16, HACK_H, 7);
                cairo_set_source_rgba(cr, 0.85, 0.92, 1.0, recent ? 0.05 : 0.026);
                cairo_fill(cr);
                cairo_set_source_rgba(cr, 0.9, 0.95, 1.0, recent ? 0.15 : 0.06);
                cairo_rectangle(cr, x + 15, yy, w - 30, 1);
                cairo_fill(cr);

                cairo_set_source_rgba(cr, DANGER.r, DANGER.g, DANGER.b, recent ? 0.95 : 0.55);
                rr(cr, x + 9, yy + 8, 2.2, HACK_H - 16, 1.1);
                cairo_fill(cr);

                char hh[16], when[40];
                fmt_heure(hh, sizeof hh, hk->t);
                fmt_ago(when, sizeof when, hk->t, now);
                txt(cr, x + 20, yy + 19, MONO, 9.0, 0, a2(ACC, 0.9), hh);
                char pays[16];
                snprintf(pays, sizeof pays, "%s", hk->pays[0] ? hk->pays : "??");
                txt(cr, x + 58, yy + 19, SANS, 6.8, 1, a2(DIM, 1), pays);
                txt_fin(cr, x + w - 14, yy + 19, SANS, 6.8, 0, a2(FAINT, 1), when);

                txt_e(cr, x + 20, yy + 38, SANS, 10.4, 1, w - 34, a2(TXT, 0.95), hk->domaine);
                char bas[96];
                if (hk->groupe[0] && hk->secteur[0]) snprintf(bas, sizeof bas, "%s · %s", hk->groupe, hk->secteur);
                else if (hk->groupe[0]) snprintf(bas, sizeof bas, "%s", hk->groupe);
                else if (hk->secteur[0]) snprintf(bas, sizeof bas, "%s", hk->secteur);
                else snprintf(bas, sizeof bas, "groupe non revendiqué");
                txt_e(cr, x + 20, yy + 51, SANS, 7.0, 0, w - 34, a2(WARN, 0.85), bas);

                if (hk->resume[0])
                    envelopper(cr, x + 20, yy + 64, SANS, 7.0, 0, w - 34, 1, 9.4,
                               a2(DIM, 0.85), hk->resume, 1);
                yy += pas;
            } else yy += pas;
        }
    }
    cairo_restore(cr);

    cairo_pattern_t *g = cairo_pattern_create_linear(0, zone_y + dispo - 34, 0, zone_y + dispo);
    cairo_pattern_add_color_stop_rgba(g, 0, 0.02, 0.03, 0.05, 0);
    cairo_pattern_add_color_stop_rgba(g, 1, 0.02, 0.03, 0.05, 0.9);
    cairo_set_source(cr, g);
    cairo_rectangle(cr, x + 1, zone_y + dispo - 34, w - 2, 34);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
    (void)focus;
}

/* ------------------------------------------------------------------ */
/* Marquise + pied                                                     */
/* ------------------------------------------------------------------ */
static void marquise(cairo_t *cr, const modele_t *m, double VW, double VH)
{
    static char texte[4000];
    static long signature = -1;
    static const faille_t *top[20];
    static int ntop;

    long sig = m->maj_failles * 31 + m->maj_hacks * 17 + m->n[0] * 7 + m->n[1] * 13 +
               m->n[2] * 19 + m->nh;
    if (sig != signature) {
        signature = sig;
        ntop = 0;
        for (int os = 0; os < NL; os++)
            for (int i = 0; i < m->n[os]; i++) {
                const faille_t *f = &m->f[os][i];
                if (f->publie <= 0) continue;
                int k = ntop < 20 ? ntop : 19;
                while (k > 0 && top[k - 1]->publie < f->publie) {
                    if (k < 20) top[k] = top[k - 1];
                    k--;
                }
                top[k] = f;
                if (ntop < 20) ntop++;
            }
        texte[0] = 0;
        for (int i = 0; i < ntop; i++) {
            char morceau[300];
            snprintf(morceau, sizeof morceau, "%s · %s — %s      ·      ",
                     top[i]->id, os_nom(top[i]->os), top[i]->titre);
            size_t l = strlen(texte);
            if (l + strlen(morceau) + 1 >= sizeof texte) break;
            memcpy(texte + l, morceau, strlen(morceau) + 1);
        }
        if (!texte[0])
            snprintf(texte, sizeof texte, "AUCUNE DONNÉE — SYNCHRONISATION EN COURS      ·      ");
        marquee_x = 0;
    }

    double y = VH - FOOT_H + 6;
    cairo_save(cr);
    cairo_rectangle(cr, M + 116, y + 2, VW - 2 * M - 126, 36);
    cairo_clip(cr);

    double largeur = txt_l(cr, SANS, 9.6, 0, texte);
    if (largeur < 10) largeur = 10;
    double x = marquee_x;
    if (x < M + 116 - largeur) marquee_x = x = x + largeur;
    for (double xx = x; xx < VW; xx += largeur)
        txt(cr, xx, y + 25, SANS, 9.6, 0, a2(TXT, 0.70), texte);
    cairo_restore(cr);

    /* fondu aux deux extrémités : une marquise coupée au milieu d'un mot se lit
     * comme un défaut d'affichage */
    cairo_pattern_t *fg = cairo_pattern_create_linear(M + 116, 0, M + 156, 0);
    cairo_pattern_add_color_stop_rgba(fg, 0, 0.02, 0.03, 0.05, 0.95);
    cairo_pattern_add_color_stop_rgba(fg, 1, 0.02, 0.03, 0.05, 0);
    cairo_set_source(cr, fg);
    cairo_rectangle(cr, M + 116, y + 2, 40, 36);
    cairo_fill(cr);
    cairo_pattern_destroy(fg);
    fg = cairo_pattern_create_linear(VW - M - 60, 0, VW - M - 20, 0);
    cairo_pattern_add_color_stop_rgba(fg, 0, 0.02, 0.03, 0.05, 0);
    cairo_pattern_add_color_stop_rgba(fg, 1, 0.02, 0.03, 0.05, 0.95);
    cairo_set_source(cr, fg);
    cairo_rectangle(cr, VW - M - 60, y + 2, 40, 36);
    cairo_fill(cr);
    cairo_pattern_destroy(fg);

    txt(cr, M + 14, y + 21, SANS, 7.2, 1, a2(ACC, 0.9), "DERNIÈRES");
    txt(cr, M + 14, y + 32, SANS, 7.2, 1, a2(ACC, 0.9), "FAILLES");
}

static void pied(cairo_t *cr, const modele_t *m, double VW, double VH)
{
    double y = VH - 30;
    long now = (long)time(NULL);
    char ago[48];
    fmt_ago(ago, sizeof ago, m->maj_failles, now);

    txt(cr, M + 4, y, SANS, 7.4, 0, a2(FAINT, 1),
        "espace  pause    1·2·3  une voie    h  hacks    m  méthode    ?  aide    q  quitter");

    char d[64], tr[160];
    fmt_nombre(d, sizeof d, (long)(m->ko_recu));
    snprintf(tr, sizeof tr, "%d req · %s ko · %.0f ms · maj %s",
             m->req_ok + m->req_ko, d, m->latence_ms, ago);
    txt_fin(cr, VW - M - 4, y, SANS, 7.4, 0, a2(FAINT, 1), tr);
}

/* ------------------------------------------------------------------ */
/* Vues secondaires                                                    */
/* ------------------------------------------------------------------ */
static void cadre_plein(cairo_t *cr, double VW, double VH)
{
    cairo_set_source_rgba(cr, 0.015, 0.022, 0.038, 0.86);
    cairo_paint(cr);
    rr(cr, M + 40, HDR_H + 10, VW - 2 * M - 80, VH - HDR_H - FOOT_H - 40, 12);
    cairo_set_source_rgba(cr, 0.03, 0.04, 0.07, 0.96);
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 1);
    cairo_set_source_rgba(cr, 0.85, 0.93, 1.0, 0.10);
    cairo_stroke(cr);
    tete_accent(cr, M + 52, HDR_H + 9.5, 240, 0.7);
}

static void vue_methode(cairo_t *cr, const modele_t *m, double VW, double VH)
{
    cadre_plein(cr, VW, VH);
    double x = M + 72, y = HDR_H + 56;
    txt(cr, x, y, SANS, 17, 1, TXT, "MÉTHODE & SOURCES");
    txt(cr, x, y + 18, SANS, 8.4, 0, a2(DIM, 1),
        "chaque chiffre affiché provient d'une des quatre sources ci-dessous ; aucune valeur n'est simulée");

    double cw = 520;
    const char *src[4][4] = {
        { "CISA KEV", "catalogue fédéral des vulnérabilités exploitées dans la nature",
          "known_exploited_vulnerabilities.json", "1808 entrées" },
        { "NIST NVD", "CVE publiées sur 30 jours, filtrées par CPE système",
          "services.nvd.nist.gov/rest/json/cves/2.0", "3 requêtes / 30 j" },
        { "FIRST EPSS", "probabilité d'exploitation à 30 jours des 40 têtes de liste",
          "api.first.org/data/v1/epss", "40 scores / jour" },
        { "ransomware.live", "victimes publiées par les groupes de rançongiciel",
          "api.ransomware.live/v1/recentvictims", "100 dernières" },
    };
    for (int i = 0; i < 4; i++) {
        double yy = y + 46 + i * 46;
        txtf(cr, x, yy, SANS, 10.0, 1, ACC, "%d. %s", i + 1, src[i][0]);
        txt_e(cr, x, yy + 14, SANS, 8.2, 0, cw - 60, a2(TXT, 0.85), src[i][1]);
        txt_e(cr, x, yy + 26, MONO, 7.2, 0, cw - 60, a2(FAINT, 1), src[i][2]);
        txt_fin(cr, x + cw, yy, SANS, 7.2, 0, a2(FAINT, 1), src[i][3]);
    }

    double yb = y + 46 + 4 * 46 + 12;
    txt(cr, x, yb, SANS, 10.0, 1, ACC, "PRIORITÉ (0-100)");
    txt_e(cr, x, yb + 17, SANS, 8.2, 0, cw - 20, a2(TXT, 0.88),
        "score = 40 × exploité (KEV) + 12 × rançon + 28 × CVSS/10 + 10 × EPSS + 10 × récence");
    txt_e(cr, x, yb + 31, SANS, 7.6, 0, cw - 20, a2(FAINT, 1),
        "récence : demi-vie de 25 jours, comptée depuis l'entrée au catalogue KEV pour une faille exploitée");

    double yc = yb + 58;
    txt(cr, x, yc, SANS, 10.0, 1, WARN, "CE QUE LE MUR NE DIT PAS");
    const char *lim[5] = {
        "les voies couvrent l'écosystème de chaque système, pas les applications tierces sans lien éditeur",
        "EPSS n'est interrogé que sur 40 identifiants ; les autres restent « n.d. », jamais à zéro",
        "ransomware.live ne publie qu'une page : « victimes » est un compte de page, pas un total mondial",
        "NVD et KEV se rafraîchissent en heures ; ce mur est vivant par sa collecte, pas par la parution",
        "un CVE sans score CVSS affiche « n.d. » : l'absence de note n'est pas une gravité nulle",
    };
    for (int i = 0; i < 5; i++) {
        cairo_set_source_rgba(cr, WARN.r, WARN.g, WARN.b, 0.7);
        cairo_arc(cr, x + 3, yc + 17 + i * 14, 1.7, 0, 2 * M_PI);
        cairo_fill(cr);
        txt_e(cr, x + 12, yc + 20 + i * 14, SANS, 7.6, 0, cw - 24, a2(DIM, 0.95), lim[i]);
    }

    /* top 3 par voie, pour montrer ce que le mur retient maintenant */
    double tx = x + cw + 70;
    double cwl = (VW - M - 60 - tx) / 3.0;
    txt(cr, tx, y + 46, SANS, 10.0, 1, ACC, "TOP 3 ACTUEL PAR VOIE");
    for (int os = 0; os < NL; os++) {
        double xo = tx + os * cwl;
        txt(cr, xo, y + 68, SANS, 8.4, 1, a2(TXT, 0.9), os_nom(os));
        cairo_set_source_rgba(cr, 0.8, 0.9, 1.0, 0.07);
        cairo_rectangle(cr, xo, y + 74, cwl - 18, 1);
        cairo_fill(cr);
        for (int i = 0; i < 3 && i < m->n[os]; i++) {
            const faille_t *f = &m->f[os][i];
            char sc[8];
            snprintf(sc, sizeof sc, "%d", f->score);
            double yy = y + 94 + i * 38;
            txt(cr, xo, yy, MONO, 8.2, 0, a2(ACC, 0.8), f->id);
            txt_fin(cr, xo + cwl - 22, yy, MONO, 9.4, 1, a2(TXT, 0.9), sc);
            txt_e(cr, xo, yy + 13, SANS, 6.8, 0, cwl - 26, a2(FAINT, 1), f->titre);
        }
    }

    char b[64], b2[64];
    fmt_nombre(b, sizeof b, m->kev_total - m->kev_dans_voies);
    fmt_nombre(b2, sizeof b2, m->kev_dans_voies);
    txtf(cr, x, VH - FOOT_H - 16, SANS, 7.6, 0, a2(FAINT, 1),
         "%s entrées KEV classées dans les voies sur %s ; le reste vise des applications serveur, "
         "routeurs et appliances, hors périmètre système", b2, b);
    txt(cr, x + VW - 2 * M - 260, VH - FOOT_H - 16, MONO, 7.6, 0, a2(FAINT, 1), "m  revenir au mur");
}

static void vue_aide(cairo_t *cr, double VW, double VH)
{
    cadre_plein(cr, VW, VH);
    double x = M + 72, y = HDR_H + 56;
    txt(cr, x, y, SANS, 17, 1, TXT, "COMMANDES");
    const char *t[2][12] = {
        { "espace", "figer / relancer le défilement", "1 2 3", "isoler Windows, macOS ou Linux",
          "h", "isoler les hacks en cours", "0", "revenir au mur complet",
          "m", "méthode, sources, formules", "?", "cette aide" },
        { "clic", "ouvrir la fiche d'une faille", "entrée", "fiche de la carte centrale",
          "r", "resynchroniser maintenant", "f", "plein écran",
          "↑ ↓", "défiler à la main", "q", "quitter" },
    };
    for (int c = 0; c < 2; c++)
        for (int i = 0; i < 6; i++) {
            double yy = y + 44 + i * 30;
            double xx = x + c * 330;
            double lw = txt_l(cr, MONO, 9.6, 1, t[c][i * 2]);
            rr(cr, xx, yy - 13, lw + 14, 20, 4);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.05);
            cairo_fill(cr);
            txt(cr, xx + 7, yy + 1, MONO, 9.6, 1, ACC, t[c][i * 2]);
            txt(cr, xx + lw + 24, yy + 1, SANS, 8.6, 0, a2(DIM, 1), t[c][i * 2 + 1]);
        }
    double yl = y + 44 + 6 * 30 + 34;
    txt(cr, x, yl, SANS, 10.4, 1, ACC, "LÉGENDE");
    double lx = x + 150;
    puce(cr, lx, yl - 9, "EXPLOITÉE", DANGER);
    txt(cr, lx + 86, yl, SANS, 8.2, 0, a2(DIM, 1),
        "présente au catalogue CISA KEV : exploitation observée dans la nature");
    puce(cr, lx, yl + 13, "RANÇON", WARN);
    txt(cr, lx + 86, yl + 22, SANS, 8.2, 0, a2(DIM, 1),
        "campagne de rançongiciel connue sur ce produit");
    puce(cr, lx, yl + 35, "NOUVEAU", ACC);
    txt(cr, lx + 86, yl + 44, SANS, 8.2, 0, a2(DIM, 1),
        "arrivée depuis la synchronisation précédente");

    static const char *ln[4] = { "CRITIQUE", "ÉLEVÉE", "MOYENNE", "FAIBLE" };
    static const char *ls[4] = { "CVSS ≥ 9,0", "7,0 – 8,9", "4,0 – 6,9", "< 4,0" };
    double lc[4][3] = { { 1.00, 0.31, 0.42 }, { 1.00, 0.62, 0.26 },
                        { 1.00, 0.82, 0.40 }, { 0.55, 0.72, 0.86 } };
    double ys = yl + 70;
    for (int i = 0; i < 4; i++) {
        cairo_set_source_rgba(cr, lc[i][0], lc[i][1], lc[i][2], 0.95);
        rr(cr, lx, ys + i * 18 - 9, 3.0, 12, 1.5);
        cairo_fill(cr);
        txt(cr, lx + 12, ys + i * 18, SANS, 8.2, 0, a2(DIM, 1), ln[i]);
        txt(cr, lx + 84, ys + i * 18, MONO, 7.4, 0, a2(FAINT, 1), ls[i]);
    }
    txt(cr, lx + 180, ys, SANS, 8.2, 0, a2(DIM, 1),
        "la barre verticale d'une carte reprend la couleur de gravité ;");
    txt(cr, lx + 180, ys + 18, SANS, 8.2, 0, a2(DIM, 1),
        "un produit sans note CVSS mais exploité est tracé en rouge,");
    txt(cr, lx + 180, ys + 36, SANS, 8.2, 0, a2(DIM, 1),
        "parce que l'exploitation est certaine et la note absente");
    txt(cr, lx + 180, ys + 60, SANS, 8.2, 0, a2(FAINT, 1),
        "score 0-100 : priorité calculée, détaillée dans la vue méthode (m)");

    txt(cr, x, VH - FOOT_H - 40, SANS, 8.0, 0, a2(FAINT, 1),
        "le mur défile seul ; la fiche d'une faille rappelle l'identifiant CVE à recopier sur nvd.nist.gov/vuln/detail/");
}

static void vue_fiche(cairo_t *cr, const modele_t *m, double VW, double VH)
{
    int os = ui.sel_os, idx = ui.sel_idx;
    if (os < 0 || os >= NL || idx < 0 || idx >= m->n[os]) return;
    const faille_t *f = &m->f[os][idx];

    cadre_plein(cr, VW, VH);
    double w = 780, h = 470;
    double x = (VW - w) / 2, y = (VH - h) / 2;
    rr(cr, x, y, w, h, 12);
    cairo_set_source_rgba(cr, 0.025, 0.035, 0.058, 0.985);
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 1);
    cairo_set_source_rgba(cr, 0.85, 0.93, 1.0, 0.14);
    cairo_stroke(cr);
    tete_accent(cr, x + 20, y - 0.5, 260, 0.9);

    double sr, sg, sb;
    sev_couleur(f->cvss, &sr, &sg, &sb);
    txt(cr, x + 28, y + 40, MONO, 15, 1, a2(ACC, 1), f->id);
    txt(cr, x + 28, y + 58, SANS, 7.6, 0, a2(FAINT, 1), os_nom(os));
    char sc[8];
    snprintf(sc, sizeof sc, "%d", f->score);
    txt_fin(cr, x + w - 28, y + 44, MONO, 30, 1, C(sr, sg, sb, 1), sc);
    txt_fin(cr, x + w - 28, y + 58, SANS, 7.0, 0, a2(FAINT, 1), "PRIORITÉ / 100");

    /* titre */
    envelopper(cr, x + 28, y + 92, SANS, 14.0, 1, w - 56, 3, 19, TXT, f->titre, 1);

    /* tableau de mesures */
    double yy = y + 164;
    struct { const char *k; char v[64]; } mes[8];
    int nm = 0;
    snprintf(mes[nm].v, 64, "%s", sev_nom(f->cvss)); mes[nm++].k = "GRAVITÉ";
    snprintf(mes[nm].v, 64, "%.1f / 10", f->cvss); mes[nm++].k = "CVSS";
    char ep[24]; if (f->epss > 0) fmt_pct(ep, sizeof ep, f->epss); else snprintf(ep, sizeof ep, "n.d.");
    snprintf(mes[nm].v, 64, "%s", ep); mes[nm++].k = "EPSS";
    snprintf(mes[nm].v, 64, "%s", f->kev ? "oui" : "non"); mes[nm++].k = "EXPLOITÉE (KEV)";
    snprintf(mes[nm].v, 64, "%s", f->ransom ? "oui" : "non"); mes[nm++].k = "CAMPAGNE RANÇON";
    char d1[24]; fmt_date(d1, sizeof d1, f->publie);
    snprintf(mes[nm].v, 64, "%s", d1); mes[nm++].k = "PUBLIÉE";
    char d2[24]; fmt_date(d2, sizeof d2, f->ajoute);
    snprintf(mes[nm].v, 64, "%s", f->ajoute ? d2 : "—"); mes[nm++].k = "AJOUTÉE KEV";
    snprintf(mes[nm].v, 64, "%s", f->source == SRC_KEV ? "CISA KEV" : "NIST NVD"); mes[nm++].k = "SOURCE";

    for (int i = 0; i < nm; i++) {
        double xx = x + 28 + (i % 4) * 186;
        double yl = yy + (i / 4) * 40;
        txt(cr, xx, yl, SANS, 6.6, 1, a2(FAINT, 1), mes[i].k);
        coul_t cv = (i == 0 || i == 1) ? C(sr, sg, sb, 1) : (i == 3 && f->kev ? DANGER : TXT);
        txt(cr, xx, yl + 16, SANS, 10.2, 1, a2(cv, 0.95), mes[i].v);
    }

    double yd = yy + 88;
    txt(cr, x + 28, yd, SANS, 6.6, 1, a2(FAINT, 1), "ÉDITEUR / PRODUIT");
    char meta[128];
    snprintf(meta, sizeof meta, "%s%s%s", f->editeur[0] ? f->editeur : "non publié",
             f->produit[0] ? " · " : "", f->produit);
    txt(cr, x + 28, yd + 16, SANS, 9.6, 0, a2(TXT, 0.9), meta);

    txt(cr, x + 28, yd + 48, SANS, 6.6, 1, a2(FAINT, 1), "DESCRIPTION");
    envelopper(cr, x + 28, yd + 64, SANS, 8.6, 0, w - 56, 5, 12.4, a2(DIM, 0.95), f->detail, 1);

    txt(cr, x + 28, y + h - 20, SANS, 7.2, 0, a2(FAINT, 1),
        "nvd.nist.gov/vuln/detail/");
    txt(cr, x + 28 + txt_l(cr, SANS, 7.2, 0, "nvd.nist.gov/vuln/detail/"), y + h - 20,
        MONO, 7.2, 0, a2(ACC, 0.85), f->id);
    txt_fin(cr, x + w - 28, y + h - 20, SANS, 7.2, 0, a2(FAINT, 1), "échap  fermer");
}

/* ------------------------------------------------------------------ */
void rendu_init(void)
{
    off_l[0] = 0; off_l[1] = 37; off_l[2] = 74;
    off_h = 0;
    marquee_x = 0;
}

void rendu_animer(double dt)
{
    if (dt > 0.5) dt = 0.5;
    t_glob += dt;
    if (ui.pause) return;
    for (int i = 0; i < NL; i++) {
        off_l[i] += dt * 13.0 * (1.0 + i * 0.07);
        if (off_l[i] > 1e7) off_l[i] = fmod(off_l[i], 1e6);
    }
    off_h += dt * 10.5;
    if (off_h > 1e7) off_h = fmod(off_h, 1e6);
    marquee_x -= dt * 42.0;
    if (marquee_x < -6000) marquee_x = 0;
}

void rendu_hacks_defiler(double delta) { off_h += delta; }

void rendu_defiler(double delta)
{
    for (int i = 0; i < NL; i++) {
        off_l[i] += delta;
        if (off_l[i] < 0) off_l[i] = 1e6 + off_l[i];
    }
    off_h += delta;
    if (off_h < 0) off_h = 1e6 + off_h;
}

void rendu_dessiner(cairo_t *cr, int W, int H, double t)
{
    double VW, VH, U;
    rendu_taille_virtuelle(W, H, &VW, &VH, &U);
    t_glob = t;
    if (sans < 0) { const char *e = getenv("SECURITY_SANS"); sans = e ? atoi(e) : 0; }
    coupe = sans;

    if (!fond || fond_w != W || fond_h != H || fabs(fond_u - U) > 1e-6)
        cuire_fond(W, H, U, VW, VH);

    if (coupe & 256) {
        cairo_set_source_rgb(cr, 0.03, 0.04, 0.07);
        cairo_paint(cr);
    } else {
        cairo_set_source_surface(cr, fond, 0, 0);
        cairo_paint(cr);
    }

    cairo_save(cr);
    cairo_scale(cr, U, U);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);

    nzones = 0;
    const modele_t *m = &vue;
    double top = HDR_H, bot = VH - FOOT_H;

    if (!(coupe & 8)) entete(cr, m, VW, t);

    dispo_t d = disposition(VW);
    double rw = d.rw, x_r = d.x_r, voie_w = d.voie_w;
    int compact = d.compact;

    if (ui.vue == 0) {
        if (compact) {
            int rot = ((int)(t / 16.0)) % 4;
            if (rot < 3) {
                if (!(coupe & 1)) dessiner_voie(cr, m, rot, M, top, VW - 2 * M, bot - top, 0);
            } else if (!(coupe & 2)) dessiner_hacks(cr, m, M, top, VW - 2 * M, bot - top, (long)t, 0);
        } else {
            if (!(coupe & 1))
                for (int i = 0; i < NL; i++)
                    dessiner_voie(cr, m, i, M + i * (voie_w + 16), top, voie_w, bot - top, 0);
            if (rw > 0 && !(coupe & 2)) dessiner_hacks(cr, m, x_r, top, rw, bot - top, (long)t, 0);
        }
    } else if (ui.vue >= 1 && ui.vue <= 3) {
        dessiner_voie(cr, m, ui.vue - 1, M, top, VW - 2 * M, bot - top, 1);
    } else if (ui.vue == 4) {
        dessiner_hacks(cr, m, M, top, VW - 2 * M, bot - top, (long)t, 1);
    }

    if (!(coupe & 4)) marquise(cr, m, VW, VH);
    if (!(coupe & 16)) pied(cr, m, VW, VH);

    if (ui.vue == 5) vue_methode(cr, m, VW, VH);
    if (ui.vue == 6) vue_aide(cr, VW, VH);
    if (ui.fiche) vue_fiche(cr, m, VW, VH);

    cairo_restore(cr);
}

int rendu_clic(double x, double y)
{
    for (int i = 0; i < nzones; i++) {
        zone_t *z = &zones[i];
        if (x >= z->x && x <= z->x + z->w && y >= z->y && y <= z->y + z->h) {
            ui.sel_os = z->os;
            ui.sel_idx = z->idx;
            ui.fiche = 1;
            return 1;
        }
    }
    return 0;
}
