/* security.c — fenêtre GTK4, clavier, modes hors écran, collecte en fond.
 *
 *   security                     le mur, collecte immédiate puis périodique
 *   security --shot f.png [--vue N] [--size 1920x1200]
 *   security --info              résumé texte (cache ou jeu de test)
 *   security --autotest          invariants internes, sans écran ni réseau
 *   security --bench 120         coût par image hors écran
 *   security --version | --help
 */
#include "security.h"

#include <glib/gstdio.h>
#include <locale.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

modele_t  vue;
etat_ui_t ui = { 0, 0, 0, 0, 0, 0.0 };

static GtkWidget  *aire;
static GtkWindow  *fenetre;
static double      t_depart;
static GMutex      verrou_vue;
static int         travail_failles, travail_hacks;
static int         fps = 24;
static int         en_collecte;

/* ------------------------------------------------------------------ */
static void invalider(void)
{
    if (aire) gtk_widget_queue_draw(aire);
}

static void statut(const char *fmt, ...)
{
    static char tampon[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tampon, sizeof tampon, fmt, ap);
    va_end(ap);
    utf8_nettoyer(tampon);
    snprintf(vue.etat, sizeof vue.etat, "%s", tampon);
}

/* ------------------------------------------------------------------ */
/* Collecte en tâche de fond : la fenêtre ne fait jamais d'appel réseau. */
/* ------------------------------------------------------------------ */
static gboolean publier_failles(gpointer d)
{
    modele_t *m = d;
    g_mutex_lock(&verrou_vue);
    int ok = vue.req_ok + m->req_ok, ko = vue.req_ko + m->req_ko;
    double ko_recu = vue.ko_recu + m->ko_recu;
    m->req_ok = ok; m->req_ko = ko; m->ko_recu = ko_recu;
    vue = *m;
    g_mutex_unlock(&verrou_vue);
    if (getenv("SECURITY_DEBUG"))
        fprintf(stderr, "publié : n=%d/%d/%d kev=%d req=%d\n", vue.n[0], vue.n[1], vue.n[2],
                vue.kev_total, vue.req_ok + vue.req_ko);
    g_free(m);
    travail_failles = 0;
    invalider();
    return G_SOURCE_REMOVE;
}

static gboolean publier_hacks(gpointer d)
{
    modele_t *m = d;
    g_mutex_lock(&verrou_vue);
    int ok = vue.req_ok + m->req_ok, ko = vue.req_ko + m->req_ko;
    double ko_recu = vue.ko_recu + m->ko_recu;
    m->req_ok = ok; m->req_ko = ko; m->ko_recu = ko_recu;
    vue = *m;
    g_mutex_unlock(&verrou_vue);
    g_free(m);
    travail_hacks = 0;
    invalider();
    return G_SOURCE_REMOVE;
}

static modele_t *copie_modele(void)
{
    modele_t *m = g_malloc0(sizeof *m);
    g_mutex_lock(&verrou_vue);
    *m = vue;
    g_mutex_unlock(&verrou_vue);
    m->req_ok = m->req_ko = 0;
    m->ko_recu = 0;
    m->latence_ms = 0;
    return m;
}

static gpointer fil_failles(gpointer d)
{
    (void)d;
    modele_t *m = copie_modele();
    donnees_rafraichir_failles(m);
    g_idle_add(publier_failles, m);
    return NULL;
}

static gpointer fil_hacks(gpointer d)
{
    (void)d;
    modele_t *m = copie_modele();
    donnees_rafraichir_hacks(m);
    g_idle_add(publier_hacks, m);
    return NULL;
}

static void lancer_failles(void)
{
    if (travail_failles) return;
    travail_failles = 1;
    statut("synchronisation des failles…");
    invalider();
    g_thread_unref(g_thread_new("failles", fil_failles, NULL));
}

static void lancer_hacks(void)
{
    if (travail_hacks) return;
    travail_hacks = 1;
    g_thread_unref(g_thread_new("hacks", fil_hacks, NULL));
}

static gboolean minuteur_failles(gpointer d) { (void)d; lancer_failles(); return G_SOURCE_CONTINUE; }
static gboolean minuteur_hacks(gpointer d) { (void)d; lancer_hacks(); return G_SOURCE_CONTINUE; }

/* ------------------------------------------------------------------ */
/* Cadence pilotée par le coût réel : une image plein cadre ne doit pas coûter
 * un quart de cœur. On mesure le temps CPU du processus (utime+stime de
 * /proc/self/stat) toutes les deux secondes et on espace les images en
 * conséquence — la mesure inclut le téléversement de texture par GSK, que le
 * temps passé dans draw_func ne voit pas. */
static double cpu_ms_image = 12.0;
static guint64 cpu_ticks(void)
{
    FILE *f = fopen("/proc/self/stat", "r");
    if (!f) return 0;
    char buf[2048];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    char *p = strrchr(buf, ')');
    if (!p) return 0;
    /* après « ) » : état = champ 3 ; utime = champ 14 (index 11), stime = 15 (12) */
    unsigned long long ch[40] = { 0 };
    int k = 0;
    for (char *q = p + 1; *q && k < 40; ) {
        while (*q == ' ') q++;
        if (!*q) break;
        ch[k++] = strtoull(q, NULL, 10);
        while (*q && *q != ' ') q++;
    }
    if (k < 13) return 0;
    return ch[11] + ch[12];
}

static gboolean battre(gpointer d)
{
    (void)d;
    static gint64 dernier, dernier_mesure;
    static guint64 t_cpu;
    static int images, hz;
    static double intervalle = 41.0;
    if (!hz) hz = (int)sysconf(_SC_CLK_TCK);

    gint64 t = g_get_monotonic_time();
    if (dernier && (t - dernier) / 1000.0 < intervalle) return G_SOURCE_CONTINUE;
    double dt = dernier ? (t - dernier) / 1e6 : 1.0 / fps;
    dernier = t;

    rendu_animer(dt);
    invalider();
    images++;

    if (!dernier_mesure) { dernier_mesure = t; t_cpu = cpu_ticks(); return G_SOURCE_CONTINUE; }
    if (t - dernier_mesure > 2000000 && images >= 4) {
        guint64 c = cpu_ticks();
        double ms = (double)(c - t_cpu) * 1000.0 / (hz > 0 ? hz : 100) / images;
        if (ms > 0.5 && ms < 500) cpu_ms_image = cpu_ms_image * 0.5 + ms * 0.5;
        /* viser ~20 % d'un cœur, bornes 24 à 8 images/s */
        intervalle = cpu_ms_image * 3.5;
        if (intervalle < 33) intervalle = 33;
        if (intervalle > 140) intervalle = 140;
        if (getenv("SECURITY_DEBUG"))
            fprintf(stderr, "cadence : %.2f ms/image, intervalle %.0f ms, %d images\n",
                    cpu_ms_image, intervalle, images);
        dernier_mesure = t; t_cpu = c; images = 0;
    }
    return G_SOURCE_CONTINUE;
}

static void dessiner(GtkDrawingArea *a, cairo_t *cr, int w, int h, gpointer d)
{
    (void)a; (void)d;
    if (w <= 1 || h <= 1) return;
    rendu_dessiner(cr, w, h, maintenant() - t_depart);
}

static void coordonnees_virtuelles(double x, double y, double *vx, double *vy)
{
    int W = gtk_widget_get_width(aire), H = gtk_widget_get_height(aire);
    double VW, VH, U;
    rendu_taille_virtuelle(W, H, &VW, &VH, &U);
    *vx = x / U;
    *vy = y / U;
}

static void sur_clic(GtkGestureClick *g, int n, double x, double y, gpointer d)
{
    (void)g; (void)n; (void)d;
    double vx, vy;
    coordonnees_virtuelles(x, y, &vx, &vy);
    if (ui.fiche) { ui.fiche = 0; invalider(); return; }
    rendu_clic(vx, vy);
    invalider();
}

static void sur_defilement(GtkEventControllerScroll *c, double dx, double dy, gpointer d)
{
    (void)c; (void)dx; (void)d;
    rendu_defiler(dy * 60);
    invalider();
}

static gboolean sur_touche(GtkEventControllerKey *c, guint cle, guint code,
                           GdkModifierType mod, gpointer d)
{
    (void)c; (void)code; (void)mod; (void)d;
    switch (cle) {
    case GDK_KEY_space:
        ui.pause = !ui.pause;
        statut(ui.pause ? "défilement figé" : "défilement repris");
        break;
    case GDK_KEY_1: ui.vue = 1; break;
    case GDK_KEY_2: ui.vue = 2; break;
    case GDK_KEY_3: ui.vue = 3; break;
    case GDK_KEY_0: ui.vue = 0; ui.fiche = 0; break;
    case GDK_KEY_h: ui.vue = (ui.vue == 4) ? 0 : 4; break;
    case GDK_KEY_m: ui.vue = (ui.vue == 5) ? 0 : 5; break;
    case GDK_KEY_question:
    case GDK_KEY_slash: ui.vue = (ui.vue == 6) ? 0 : 6; break;
    case GDK_KEY_Escape:
        if (ui.fiche) ui.fiche = 0;
        else ui.vue = 0;
        break;
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
        if (!ui.fiche && ui.vue == 0) { ui.sel_os = 0; ui.sel_idx = 0; ui.fiche = 1; }
        break;
    case GDK_KEY_Up: rendu_defiler(-48); break;
    case GDK_KEY_Down: rendu_defiler(48); break;
    case GDK_KEY_r:
        if (!en_collecte) {
            en_collecte = 1;
            lancer_failles();
            lancer_hacks();
            statut("resynchronisation demandée");
        }
        break;
    case GDK_KEY_f:
    case GDK_KEY_F11:
        if (gtk_window_is_fullscreen(fenetre)) gtk_window_unfullscreen(fenetre);
        else gtk_window_fullscreen(fenetre);
        break;
    case GDK_KEY_q:
    case GDK_KEY_Q:
        if (fenetre) gtk_window_close(fenetre);
        return TRUE;
    default:
        return FALSE;
    }
    invalider();
    return TRUE;
}

static void activer(GtkApplication *app, gpointer d)
{
    (void)d;
    /* gtk_init rappelle setlocale(LC_ALL, "") : sans ce rappel, strtod lit
     * « 2.5 » comme « 2 » et tout JSON contenant un décimal échoue au parse. */
    setlocale(LC_NUMERIC, "C");
    if (fenetre) { gtk_window_present(fenetre); return; }

    fenetre = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_title(fenetre, "SECURITY — mur de veille des failles");
    gtk_window_set_default_size(fenetre, 1680, 1050);
    gtk_window_set_icon_name(fenetre, "security");

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css,
        "window { background: #05080f; }"
        "drawingarea { background: #05080f; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    aire = gtk_drawing_area_new();
    gtk_widget_set_hexpand(aire, TRUE);
    gtk_widget_set_vexpand(aire, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(aire), dessiner, NULL, NULL);
    gtk_window_set_child(fenetre, aire);

    GtkEventController *kc = gtk_event_controller_key_new();
    g_signal_connect(kc, "key-pressed", G_CALLBACK(sur_touche), NULL);
    gtk_widget_add_controller(GTK_WIDGET(fenetre), kc);

    GtkGesture *clic = gtk_gesture_click_new();
    g_signal_connect(clic, "pressed", G_CALLBACK(sur_clic), NULL);
    gtk_widget_add_controller(aire, GTK_EVENT_CONTROLLER(clic));

    GtkEventController *sc = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(sc, "scroll", G_CALLBACK(sur_defilement), NULL);
    gtk_widget_add_controller(aire, sc);

    t_depart = maintenant();
    rendu_init();

    /* premier remplissage depuis le cache, sans réseau */
    int eu = donnees_charger_cache(&vue);
    if (getenv("SECURITY_DEBUG"))
        fprintf(stderr, "cache : eu=%d n=%d/%d/%d kev=%d hacks=%d\n", eu, vue.n[0], vue.n[1],
                vue.n[2], vue.kev_total, vue.nh);
    if (eu) statut("cache local · synchronisation…");
    else statut("aucune donnée locale · synchronisation…");

    gtk_window_present(fenetre);

    g_timeout_add((guint)(1000 / fps), battre, NULL);
    lancer_failles();
    lancer_hacks();
    g_timeout_add_seconds(120, minuteur_hacks, NULL);
    g_timeout_add_seconds(600, minuteur_failles, NULL);
}

/* ------------------------------------------------------------------ */
/* Modes hors écran                                                    */
/* ------------------------------------------------------------------ */
static int  g_live_pret;
static modele_t g_live;

static int charger(modele_t *m)
{
    if (g_live_pret) { *m = g_live; return 1; }
    const char *fx = getenv("SECURITY_FIXTURES");
    if (fx && *fx) return donnees_charger_fixtures(m, fx);
    return donnees_charger_cache(m);
}

static void mode_info(void)
{
    modele_t m;
    charger(&m);
    long smax = 0;
    for (int os = 0; os < NL; os++)
        if (m.n[os] && m.f[os][0].score > smax) smax = m.f[os][0].score;

    printf("version %s\n", APP_VERSION);
    printf("etat %s\n", m.etat);
    printf("live %d\n", m.live);
    printf("kev_total %d\n", m.kev_total);
    printf("kev_ajout_7j %d\n", m.kev_ajout_7j);
    printf("kev_ajout_auj %d\n", m.kev_ajout_auj);
    printf("cve_recentes_win %d\n", m.recentes[OS_WIN]);
    printf("cve_recentes_mac %d\n", m.recentes[OS_MAC]);
    printf("cve_recentes_linux %d\n", m.recentes[OS_LIN]);
    printf("n_win %d\n", m.n[OS_WIN]);
    printf("n_mac %d\n", m.n[OS_MAC]);
    printf("n_linux %d\n", m.n[OS_LIN]);
    printf("prio_win %d\n", m.n[OS_WIN] ? m.f[OS_WIN][0].score : 0);
    printf("prio_mac %d\n", m.n[OS_MAC] ? m.f[OS_MAC][0].score : 0);
    printf("prio_linux %d\n", m.n[OS_LIN] ? m.f[OS_LIN][0].score : 0);
    printf("prio_max %ld\n", smax);
    printf("kev_dans_voies %d\n", m.kev_dans_voies);
    printf("hacks %d\n", m.nh);
    printf("attaques_24h %d\n", m.attaques_24h);
    printf("maj_failles %ld\n", m.maj_failles);
    printf("maj_hacks %ld\n", m.maj_hacks);
    printf("req_ok %d\n", m.req_ok);
    printf("req_ko %d\n", m.req_ko);
    if (m.n[OS_WIN]) printf("tete_win %s %d\n", m.f[OS_WIN][0].id, m.f[OS_WIN][0].score);
    if (m.n[OS_MAC]) printf("tete_mac %s %d\n", m.f[OS_MAC][0].id, m.f[OS_MAC][0].score);
    if (m.n[OS_LIN]) printf("tete_linux %s %d\n", m.f[OS_LIN][0].id, m.f[OS_LIN][0].score);
}

static void mode_shot(const char *fichier, int W, int H, int v, int avance)
{
    modele_t m;
    charger(&m);
    static modele_t copie;
    copie = m;
    vue = copie;
    ui.vue = v;
    rendu_init();
    for (int i = 0; i < avance; i++) rendu_animer(1.0 / 24.0);

    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H);
    cairo_t *cr = cairo_create(s);
    rendu_dessiner(cr, W, H, 3.0);
    cairo_destroy(cr);
    cairo_surface_write_to_png(s, fichier);
    cairo_surface_destroy(s);
    printf("image %s %dx%d vue %d\n", fichier, W, H, v);
}

static void mode_bench(int images)
{
    if (images < 10) images = 10;
    modele_t m;
    charger(&m);
    static modele_t copie;
    copie = m;
    vue = copie;
    rendu_init();
    int W = 1920, H = 1200;
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H);
    cairo_t *cr = cairo_create(s);

    rendu_dessiner(cr, W, H, 1.0);           /* cuisson du fond */
    gint64 t0 = g_get_monotonic_time();
    for (int i = 0; i < images; i++) {
        rendu_animer(1.0 / 24.0);
        rendu_dessiner(cr, W, H, 1.0 + i / 24.0);
    }
    gint64 t1 = g_get_monotonic_time();
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    printf("fond+contenu %dx%d : %.2f ms/image sur %d images\n",
           W, H, (t1 - t0) / 1000.0 / images, images);
}

/* Invariants internes, sans écran ni réseau. */
static int mode_autotest(void)
{
    int ok = 0, ko = 0;
    modele_t m;
    int eu = charger(&m);
    if (!eu) { printf("ko chargement du jeu de test\n"); return 1; }
    ok++;

    /* 1. compteurs cohérents */
    for (int os = 0; os < NL; os++) {
        if (m.n[os] < 0 || m.n[os] > MAX_IT) { printf("ko n[%d]=%d\n", os, m.n[os]); ko++; }
        else ok++;
    }

    /* 2. un identifiant unique par voie, priorité bornée, tri décroissant */
    for (int os = 0; os < NL; os++) {
        int doublon = 0, borne = 0, tri = 0;
        for (int i = 0; i < m.n[os]; i++) {
            if (m.f[os][i].score < 0 || m.f[os][i].score > 100) borne++;
            if (i && m.f[os][i].score > m.f[os][i - 1].score) tri++;
            for (int j = i + 1; j < m.n[os]; j++)
                if (!strcmp(m.f[os][i].id, m.f[os][j].id)) doublon++;
        }
        if (doublon) { printf("ko doublons voie %d : %d\n", os, doublon); ko++; } else ok++;
        if (borne) { printf("ko priorité hors bornes voie %d : %d\n", os, borne); ko++; } else ok++;
        if (tri) { printf("ko tri voie %d : %d inversions\n", os, tri); ko++; } else ok++;
    }

    /* 3. chaque élément classé dans sa voie */
    int mal = 0;
    for (int os = 0; os < NL; os++)
        for (int i = 0; i < m.n[os]; i++) {
            const faille_t *f = &m.f[os][i];
            if (strncmp(f->id, "CVE-", 4)) mal++;
            if (!f->titre[0]) mal++;
            if (f->os != os) mal++;
        }
    if (mal) { printf("ko fiches incomplètes : %d\n", mal); ko++; } else ok++;

    /* 4. hacks triés par date décroissante */
    int inv = 0;
    for (int i = 1; i < m.nh; i++) if (m.h[i].t > m.h[i - 1].t) inv++;
    if (inv) { printf("ko tri des hacks : %d\n", inv); ko++; } else ok++;

    /* 5. formatage */
    char b[32];
    fmt_nombre(b, sizeof b, 1808);
    if (strcmp(b, "1\xC2\xA0""808")) { printf("ko fmt_nombre: %s\n", b); ko++; } else ok++;
    fmt_pct(b, sizeof b, 0.99999);
    if (strstr(b, "100")) ok++; else { printf("ko fmt_pct: %s\n", b); ko++; }
    if (iso_epoch("2026-11-27T11:32:52.949834+00:00") > 1700000000L) ok++;
    else { printf("ko iso_epoch: %ld\n", iso_epoch("2026-11-27T11:32:52+00:00")); ko++; }

    /* 6. nettoyage UTF-8 */
    char sale[16];
    memcpy(sale, "ab\xC3\x28z", 5);
    sale[5] = 0;
    utf8_nettoyer(sale);
    if (strcmp(sale, "ab?(z")) { printf("ko utf8: %s\n", sale); ko++; } else ok++;

    /* 7. EPSS présente pour au moins une tête de voie si le fichier existe */
    if (m.n[0] && m.f[0][0].epss >= 0) ok++;

    /* 8. le même jeu sous locale française doit donner les mêmes compteurs */
    if (setlocale(LC_ALL, "fr_FR.UTF-8")) {
        modele_t fr;
        int eu2 = charger(&fr);
        int meme = eu2 && fr.n[0] == m.n[0] && fr.n[1] == m.n[1] &&
                   fr.n[2] == m.n[2] && fr.kev_total == m.kev_total && fr.nh == m.nh;
        setlocale(LC_ALL, "");
        setlocale(LC_NUMERIC, "C");
        if (!meme) { printf("ko locale fr : %d/%d/%d contre %d/%d/%d\n",
                            fr.n[0], fr.n[1], fr.n[2], m.n[0], m.n[1], m.n[2]); ko++; }
        else ok++;
    }

    printf("%d ok, %d ko\n", ok, ko);
    return ko ? 1 : 0;
}

static void mode_version(void)
{
    printf("SECURITY %s — mur de veille des failles\n", APP_VERSION);
    printf("sources : CISA KEV · NIST NVD (API 2.0) · FIRST EPSS · ransomware.live\n");
    printf("trois voies (Windows, macOS, Linux) + hacks en cours · données réelles, aucune simulée\n");
}

static void mode_aide(void)
{
    printf("usage : security [options]\n"
           "  --shot FICHIER --size LxH --vue N   rendu PNG hors écran (vue 0 à 6)\n"
           "  --info                              résumé texte des données chargées\n"
           "  --autotest                          invariants internes (jeu de test)\n"
           "  --bench [N]                         coût par image hors écran\n"
           "  --live                              force une collecte réseau avant --info/--shot\n"
           "  --version                           version et sources\n"
           "  --help                              cette aide\n"
           "\n"
           "touches : espace figer · 1 2 3 isoler une voie · h hacks · m méthode · ? aide\n"
           "          r resynchroniser · f plein écran · q quitter\n"
           "environnement : SECURITY_FIXTURES=dossier pour un jeu de test hors ligne\n");
}

int main(int argc, char **argv)
{
    setlocale(LC_ALL, "");
    setlocale(LC_NUMERIC, "C");

    const char *shot = NULL;
    int W = 1920, H = 1200, v = 0, bench = 0, images = 120, avance = 90;
    int autotest = 0, info = 0, live = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--version")) { mode_version(); return 0; }
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) { mode_aide(); return 0; }
        if (!strcmp(argv[i], "--shot") && i + 1 < argc) { shot = argv[++i]; continue; }
        if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            int a, b;
            if (sscanf(argv[++i], "%dx%d", &a, &b) == 2 && a > 200 && b > 200) { W = a; H = b; }
            continue;
        }
        if (!strcmp(argv[i], "--vue") && i + 1 < argc) { v = atoi(argv[++i]); continue; }
        if (!strcmp(argv[i], "--avance") && i + 1 < argc) { avance = atoi(argv[++i]); continue; }
        if (!strcmp(argv[i], "--bench")) {
            bench = 1;
            if (i + 1 < argc && argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9') images = atoi(argv[++i]);
            continue;
        }
        if (!strcmp(argv[i], "--autotest")) { autotest = 1; continue; }
        if (!strcmp(argv[i], "--info")) { info = 1; continue; }
        if (!strcmp(argv[i], "--live")) { live = 1; continue; }
    }

    if (live && (info || shot)) {
        modele_t m;
        memset(&m, 0, sizeof m);
        donnees_charger_cache(&m);
        donnees_rafraichir_failles(&m);
        donnees_rafraichir_hacks(&m);
        /* le modèle collecté sert directement : --info doit dire l'état du réseau */
        g_live = m;
        g_live_pret = 1;
    }
    if (autotest) return mode_autotest();
    if (info) { mode_info(); return 0; }
    if (shot) { mode_shot(shot, W, H, v, avance); return 0; }
    if (bench) { mode_bench(images); return 0; }

    GtkApplication *app = gtk_application_new(APP_ID, G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(activer), NULL);
    int s = g_application_run(G_APPLICATION(app), 1, argv);
    g_object_unref(app);
    return s;
}
