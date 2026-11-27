/* security.h — mur de veille des failles : modèle, interface, dessin. */
#ifndef SECURITY_H
#define SECURITY_H

#include <cairo.h>
#include <gtk/gtk.h>
#include <stddef.h>

#define APP_ID      "org.taz.security"
#define APP_VERSION "1.0.0"

#define MAX_IT   560
#define MAX_HACK 160
#define NL       3

enum { OS_WIN = 0, OS_MAC = 1, OS_LIN = 2 };
enum { SRC_KEV = 0, SRC_NVD = 1 };

/* Une faille affichée dans une des trois voies. */
typedef struct {
    char  id[20];          /* CVE-2026-120705 */
    char  titre[200];      /* nom court, déjà nettoyé en UTF-8 */
    char  detail[420];     /* description longue pour la fiche */
    char  editeur[48];
    char  produit[64];
    float cvss;
    float epss;            /* probabilité d'exploitation (0..1) */
    long  publie;          /* epoch */
    long  ajoute;          /* epoch d'ajout au catalogue KEV, 0 sinon */
    short os;
    short kev;
    short ransom;
    short source;          /* SRC_KEV / SRC_NVD */
    short score;           /* priorité 0..100 */
    short nouvelle;        /* arrivée depuis la dernière synchro */
} faille_t;

/* Une attaque revendiquée / fuite publiée. */
typedef struct {
    long t;
    char domaine[96];
    char pays[8];
    char groupe[40];
    char secteur[48];
    char resume[300];
} hack_t;

typedef struct {
    faille_t f[NL][MAX_IT];
    int      n[NL];
    hack_t   h[MAX_HACK];
    int      nh;

    long maj_failles, maj_hacks, maj_epss;
    int  kev_total, kev_ajout_7j, kev_ajout_auj;
    int  recentes[NL];          /* totalResults NVD (30 j) par OS */
    int  attaques_24h, victimes_7j, kev_dans_voies;
    int  req_ok, req_ko;
    double ko_recu, latence_ms;
    int  live;                  /* 1 = réseau, 0 = cache / fixtures */
    int  cycle;
    char etat[160];
} modele_t;

typedef struct { double r, g, b, a; } coul_t;

typedef struct {
    int vue;        /* 0 mur, 1..3 voie ciblée, 4 hacks, 5 méthode, 6 aide */
    int pause;
    int sel_os, sel_idx;
    int fiche;      /* 1 = fiche détaillée ouverte */
    double t0;
} etat_ui_t;

extern modele_t  vue;
extern etat_ui_t ui;

/* ---- texte (txt.c) -------------------------------------------------- */
coul_t C(double r, double g, double b, double a);
void   txt(cairo_t *cr, double x, double base, const char *fam, double taille,
           int gras, coul_t c, const char *s);
void   txtf(cairo_t *cr, double x, double base, const char *fam, double taille,
            int gras, coul_t c, const char *fmt, ...);
double txt_l(cairo_t *cr, const char *fam, double taille, int gras, const char *s);
void   txt_e(cairo_t *cr, double x, double base, const char *fam, double taille,
             int gras, double maxw, coul_t c, const char *s);
void   txt_ef(cairo_t *cr, double x, double base, const char *fam, double taille,
              int gras, double maxw, coul_t c, const char *fmt, ...);
void   txt_fin(cairo_t *cr, double xd, double base, const char *fam, double taille,
               int gras, coul_t c, const char *s);
void   txt_finf(cairo_t *cr, double xd, double base, const char *fam, double taille,
                int gras, coul_t c, const char *fmt, ...);

/* ---- utilitaires (util.c) ------------------------------------------- */
double maintenant(void);
void   utf8_nettoyer(char *s);
void   copier_utf8(char *dst, size_t n, const char *src);
void   fmt_nombre(char *dst, size_t n, long v);
void   fmt_pct(char *dst, size_t n, double v);
void   fmt_date(char *dst, size_t n, long t);
void   fmt_date_court(char *dst, size_t n, long t);
void   fmt_heure(char *dst, size_t n, long t);
void   fmt_ago(char *dst, size_t n, long t, long now);
long   iso_epoch(const char *s);
const char *os_nom(int os);
const char *os_nom_court(int os);
const char *sev_nom(float cvss);
void   sev_couleur(float cvss, double *r, double *g, double *b);
coul_t sev_coul(float cvss);

/* ---- données (donnees.c) -------------------------------------------- */
void donnees_chemins(char *cache, size_t n);
int  donnees_charger_cache(modele_t *m);
int  donnees_charger_fixtures(modele_t *m, const char *dir);
void donnees_rafraichir_failles(modele_t *m);
void donnees_rafraichir_hacks(modele_t *m);
void donnees_recalculer(modele_t *m);

/* ---- dessin (rendu.c) ------------------------------------------------ */
void rendu_init(void);
void rendu_animer(double dt);
void rendu_dessiner(cairo_t *cr, int W, int H, double t);
void rendu_fond_invalider(void);
int  rendu_clic(double x, double y);       /* 1 si une fiche a été visée */
void rendu_taille_virtuelle(int W, int H, double *VW, double *VH, double *U);
void rendu_hacks_defiler(double delta);
void rendu_defiler(double delta);

#endif
