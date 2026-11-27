/* donnees.c — collecte et mise en forme des failles et des attaques.
 *
 * Sources :
 *   CISA KEV    catalogue des vulnérabilités exploitées dans la nature
 *   NIST NVD    CVE publiées sur 30 jours, filtrées par CPE système
 *   FIRST EPSS  probabilité d'exploitation à 30 jours
 *   ransomware.live  victimes publiées par les groupes de rançongiciel
 *
 * Aucune valeur n'est inventée : une source injoignable garde les données du
 * cache précédent et l'état le dit. Le tri des voies est une priorité calculée,
 * écrite dans la vue MÉTHODE.
 */
#include "security.h"
#include "json.h"

#include <gio/gio.h>
#include <stdarg.h>
#include <libsoup/soup.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

static SoupSession *session;
static GMutex        verrou_session;
static modele_t      T;                 /* zone de travail, ~1,3 Mo */
static long          g_now;

/* ------------------------------------------------------------------ */
static void dossier_cache(char *dst, size_t n)
{
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && *xdg) snprintf(dst, n, "%s/security", xdg);
    else {
        const char *h = getenv("HOME");
        snprintf(dst, n, "%s/.local/share/security", h ? h : ".");
    }
}

void donnees_chemins(char *cache, size_t n)
{
    char base[400];
    dossier_cache(base, sizeof base);
    snprintf(cache, n, "%s/cache", base);
    g_mkdir_with_parents(cache, 0755);
}

/* ------------------------------------------------------------------ */
static int lire_fichier(const char *chemin, char **buf, size_t *n)
{
    return g_file_get_contents(chemin, buf, n, NULL) ? 1 : 0;
}

static long mtime_fichier(const char *chemin)
{
    struct stat st;
    if (stat(chemin, &st) != 0) return 0;
    return (long)st.st_mtime;
}

/* ------------------------------------------------------------------ */
/* Téléchargement. Écrit le fichier de cache par rename atomique.      */
/* ------------------------------------------------------------------ */
static int telecharger(const char *url, const char *dossier, const char *nom,
                       modele_t *m, SoupSession *s)
{
    char chemin[512], tmp[560];
    snprintf(chemin, sizeof chemin, "%s/%s", dossier, nom);
    snprintf(tmp, sizeof tmp, "%s/.tmp-%s", dossier, nom);

    SoupMessage *msg = soup_message_new("GET", url);
    if (!msg) { m->req_ko++; return 0; }
    SoupMessageHeaders *h = soup_message_get_request_headers(msg);
    soup_message_headers_replace(h, "User-Agent", "SECURITY/1.0 (veille failles; taz)");
    soup_message_headers_replace(h, "Accept", "application/json");

    gint64 t0 = g_get_monotonic_time();
    GError *err = NULL;
    GBytes *b = soup_session_send_and_read(s, msg, NULL, &err);
    guint code = soup_message_get_status(msg);
    gint64 t1 = g_get_monotonic_time();

    int ok = 0;
    if (b && code == 200) {
        gsize l = 0;
        const char *d = g_bytes_get_data(b, &l);
        if (l > 32 && g_file_set_contents(tmp, d, (gssize)l, NULL)) {
            if (rename(tmp, chemin) == 0) {
                m->ko_recu += l / 1024.0;
                m->req_ok++;
                double ms = (t1 - t0) / 1000.0;
                m->latence_ms = m->req_ok == 1 ? ms : m->latence_ms * 0.7 + ms * 0.3;
                ok = 1;
            }
        }
    } else {
        m->req_ko++;
    }
    if (err) g_error_free(err);
    if (b) g_bytes_unref(b);
    g_object_unref(msg);
    return ok;
}

static SoupSession *session_obtenir(void)
{
    g_mutex_lock(&verrou_session);
    if (!session) {
        session = soup_session_new();
        soup_session_set_timeout(session, 40);
        soup_session_set_user_agent(session, "SECURITY/1.0");
    }
    g_mutex_unlock(&verrou_session);
    return session;
}

/* ------------------------------------------------------------------ */
/* Classification d'un éditeur dans une des trois voies.               */
/* ------------------------------------------------------------------ */
static int contient(const char *h, const char *n)
{
    if (!h || !n || !*n) return 0;
    char bh[128], bn[32];
    snprintf(bh, sizeof bh, "%s", h);
    snprintf(bn, sizeof bn, "%s", n);
    for (char *c = bh; *c; c++) if (*c >= 'A' && *c <= 'Z') *c = (char)(*c - 'A' + 'a');
    return strstr(bh, bn) != NULL;
}

static int classer(const char *editeur, const char *produit)
{
    if (contient(editeur, "microsoft") || contient(editeur, "windows") ||
        contient(produit, "windows")) return OS_WIN;
    if (contient(editeur, "apple") || contient(editeur, "macos") ||
        contient(produit, "macos") || contient(produit, "os x")) return OS_MAC;

    static const char *noms_linux[] = {
        "linux", "red hat", "redhat", "canonical", "ubuntu", "debian", "suse",
        "fedoraproject", "fedora", "almalinux", "rocky", "kernel.org", "gnu",
        "systemd", "openssh", "glibc", "oracle linux", "centos", "archlinux",
        "x.org", "cups", "polkit", "sudo", NULL
    };
    for (int i = 0; noms_linux[i]; i++)
        if (contient(editeur, noms_linux[i]) || contient(produit, noms_linux[i])) return OS_LIN;
    return -1;
}

/* ------------------------------------------------------------------ */
static void joli(char *dst, size_t n, const char *src)
{
    copier_utf8(dst, n, src);
    for (char *c = dst; *c; c++) if (*c == '_') *c = ' ';
    if (dst[0] >= 'a' && dst[0] <= 'z') dst[0] = (char)(dst[0] - 'a' + 'A');
}

static void premiere_phrase(char *dst, size_t n, const char *src)
{
    if (!src || !*src) { snprintf(dst, n, "Description non publiée"); return; }
    size_t max = n - 1;
    size_t i = 0;
    for (; src[i] && i < max && i < 175; i++) {
        if (src[i] == '.' && (src[i + 1] == ' ' || src[i + 1] == 0) && i > 40) { i++; break; }
    }
    size_t l = i < max ? i : max;
    while (l > 0 && ((unsigned char)src[l] & 0xC0) == 0x80) l--;
    memcpy(dst, src, l);
    dst[l] = 0;
    utf8_nettoyer(dst);
}

/* ------------------------------------------------------------------ */
static faille_t *emplacement(modele_t *m, int os, const char *id)
{
    for (int i = 0; i < m->n[os]; i++)
        if (!strcmp(m->f[os][i].id, id)) return &m->f[os][i];
    if (m->n[os] >= MAX_IT) return NULL;
    faille_t *f = &m->f[os][m->n[os]++];
    memset(f, 0, sizeof *f);
    snprintf(f->id, sizeof f->id, "%s", id);
    f->os = (short)os;
    return f;
}

/* ------------------------------------------------------------------ */
static float cvss_de(jv *cve)
{
    jv *met = jv_get(cve, "metrics");
    if (!met) return 0;
    static const char *cles[] = { "cvssMetricV31", "cvssMetricV40", "cvssMetricV30",
                                  "cvssMetricV2", NULL };
    for (int i = 0; cles[i]; i++) {
        jv *tab = jv_get(met, cles[i]);
        for (jv *e = jv_premier(tab); e; e = jv_suivant(e)) {
            jv *d = jv_get(e, "cvssData");
            double s = jv_num(jv_get(d, "baseScore"), -1);
            if (s > 0) return (float)s;
        }
    }
    return 0;
}

static void cpe_de(jv *cve, char *ed, size_t ned, char *pr, size_t npr)
{
    ed[0] = pr[0] = 0;
    jv *conf = jv_get(cve, "configurations");
    for (jv *c = jv_premier(conf); c; c = jv_suivant(c)) {
        jv *nodes = jv_get(c, "nodes");
        for (jv *no = jv_premier(nodes); no; no = jv_suivant(no)) {
            jv *cms = jv_get(no, "cpeMatch");
            for (jv *cm = jv_premier(cms); cm; cm = jv_suivant(cm)) {
                const char *crit = jv_str(jv_get(cm, "criteria"));
                if (!crit[0] || strncmp(crit, "cpe:2.3:", 8)) continue;
                /* cpe:2.3:part:vendor:product:version:... */
                char copie[400];
                snprintf(copie, sizeof copie, "%s", crit);
                char *ch[8];
                int k = 0;
                ch[k++] = copie;
                for (char *p = copie; *p && k < 8; p++)
                    if (*p == ':') { *p = 0; ch[k++] = p + 1; }
                if (k > 4) { joli(ed, ned, ch[3]); joli(pr, npr, ch[4]); }
                return;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
static int parse_kev(modele_t *m, const char *buf, size_t n, long now)
{
    jv *r = jv_parse(buf, n);
    if (!r) return 0;
    m->kev_total = (int)jv_num(jv_get(r, "count"), 0);
    int ajout = 0, ajout7 = 0;
    jv *vs = jv_get(r, "vulnerabilities");
    for (jv *v = jv_premier(vs); v; v = jv_suivant(v)) {
        const char *id = jv_str(jv_get(v, "cveID"));
        if (!id[0]) continue;
        const char *ed = jv_str(jv_get(v, "vendorProject"));
        const char *pr = jv_str(jv_get(v, "product"));
        long aj = iso_epoch(jv_str(jv_get(v, "dateAdded")));
        if (aj > 0) {
            if (now - aj < 86400) ajout++;
            if (now - aj < 86400 * 7) ajout7++;
        }
        int os = classer(ed, pr);
        if (os < 0) continue;
        faille_t *f = emplacement(m, os, id);
        if (!f) continue;
        f->kev = 1;
        f->source = SRC_KEV;
        f->ajoute = aj;
        f->ransom = contient(jv_str(jv_get(v, "knownRansomwareCampaignUse")), "known") ? 1 : 0;
        joli(f->editeur, sizeof f->editeur, ed);
        joli(f->produit, sizeof f->produit, pr);
        copier_utf8(f->titre, sizeof f->titre, jv_str(jv_get(v, "vulnerabilityName")));
        copier_utf8(f->detail, sizeof f->detail, jv_str(jv_get(v, "shortDescription")));
        long pub = iso_epoch(jv_str(jv_get(v, "dateAdded")));
        if (!f->publie || pub < f->publie) f->publie = pub;
    }
    m->kev_ajout_auj = ajout;
    m->kev_ajout_7j = ajout7;
    jv_free(r);
    return 1;
}

static int parse_nvd(modele_t *m, const char *buf, size_t n, int os, long now)
{
    jv *r = jv_parse(buf, n);
    if (!r) return 0;
    m->recentes[os] = (int)jv_num(jv_get(r, "totalResults"), 0);
    jv *vs = jv_get(r, "vulnerabilities");
    for (jv *v = jv_premier(vs); v; v = jv_suivant(v)) {
        jv *cve = jv_get(v, "cve");
        if (!cve) continue;
        const char *id = jv_str(jv_get(cve, "id"));
        const char *statut = jv_str(jv_get(cve, "vulnStatus"));
        if (!id[0] || contient(statut, "rejected")) continue;

        const char *desc = "";
        jv *ds = jv_get(cve, "descriptions");
        for (jv *d = jv_premier(ds); d; d = jv_suivant(d))
            if (!strcmp(jv_str(jv_get(d, "lang")), "en")) { desc = jv_str(jv_get(d, "value")); break; }
        if (!desc[0] && jv_at(ds, 0)) desc = jv_str(jv_get(jv_at(ds, 0), "value"));

        faille_t *f = emplacement(m, os, id);
        if (!f) continue;
        f->os = (short)os;
        if (f->source != SRC_KEV) f->source = SRC_NVD;
        f->publie = iso_epoch(jv_str(jv_get(cve, "published")));
        float cv = cvss_de(cve);
        if (cv > f->cvss) f->cvss = cv;
        if (!f->titre[0]) premiere_phrase(f->titre, sizeof f->titre, desc);
        if (!f->detail[0]) copier_utf8(f->detail, sizeof f->detail, desc);
        if (!f->editeur[0]) {
            char ed[48], pr[64];
            cpe_de(cve, ed, sizeof ed, pr, sizeof pr);
            copier_utf8(f->editeur, sizeof f->editeur, ed);
            copier_utf8(f->produit, sizeof f->produit, pr);
        }
    }
    jv_free(r);
    (void)now;
    return 1;
}

static int parse_epss(modele_t *m, const char *buf, size_t n)
{
    jv *r = jv_parse(buf, n);
    if (!r) return 0;
    jv *ds = jv_get(r, "data");
    for (jv *e = jv_premier(ds); e; e = jv_suivant(e)) {
        const char *id = jv_str(jv_get(e, "cve"));
        double p = jv_num(jv_get(e, "epss"), -1);
        if (p < 0) {
            const char *ps = jv_str(jv_get(e, "epss"));
            if (ps[0]) p = strtod(ps, NULL);
        }
        if (!id[0] || p < 0) continue;
        for (int os = 0; os < NL; os++)
            for (int i = 0; i < m->n[os]; i++)
                if (!strcmp(m->f[os][i].id, id)) m->f[os][i].epss = (float)p;
    }
    jv_free(r);
    return 1;
}

static int parse_hacks(modele_t *m, const char *buf, size_t n, long now)
{
    jv *r = jv_parse(buf, n);
    if (!r) return 0;
    m->nh = 0;
    int h24 = 0;
    for (jv *e = jv_premier(r); e; e = jv_suivant(e)) {
        if (m->nh >= MAX_HACK) break;
        hack_t *h = &m->h[m->nh];
        memset(h, 0, sizeof *h);
        const char *disc = jv_str(jv_get(e, "discovered"));
        if (!disc[0]) disc = jv_str(jv_get(e, "published"));
        h->t = iso_epoch(disc);
        if (!h->t) h->t = iso_epoch(jv_str(jv_get(e, "date")));
        copier_utf8(h->domaine, sizeof h->domaine, jv_str(jv_get(e, "post_title")));
        if (!h->domaine[0]) copier_utf8(h->domaine, sizeof h->domaine, jv_str(jv_get(e, "domain")));
        copier_utf8(h->pays, sizeof h->pays, jv_str(jv_get(e, "country")));
        copier_utf8(h->groupe, sizeof h->groupe, jv_str(jv_get(e, "group_name")));
        if (!h->groupe[0]) copier_utf8(h->groupe, sizeof h->groupe, jv_str(jv_get(e, "claim_gang")));
        copier_utf8(h->secteur, sizeof h->secteur, jv_str(jv_get(e, "activity")));
        copier_utf8(h->resume, sizeof h->resume, jv_str(jv_get(e, "description")));
        if (!h->domaine[0] && !h->resume[0]) continue;
        if (now - h->t < 86400) h24++;
        m->nh++;
    }
    m->attaques_24h = h24;
    m->victimes_7j = m->nh;
    jv_free(r);
    return 1;
}

/* ------------------------------------------------------------------ */
static int score_de(const faille_t *f)
{
    /* pour une faille exploitée, la date qui compte est celle de son entrée au
     * catalogue KEV : un CVE de 2019 ajouté hier est une urgence d'hier. */
    long t = f->ajoute > 0 ? f->ajoute : f->publie;
    double rec = 0.25;
    if (t > 0) {
        double age = (g_now - t) / 86400.0;
        if (age < 0) age = 0;
        rec = 1.0 / (1.0 + age / 25.0);
    }
    double s = 0.40 * f->kev + 0.12 * f->ransom + 0.28 * (f->cvss / 10.0) +
               0.10 * f->epss + 0.10 * rec;
    int v = (int)(s * 100 + 0.5);
    if (v > 100) v = 100;
    if (v < 0) v = 0;
    return v;
}

static int cmp_faille(const void *a, const void *b)
{
    const faille_t *x = a, *y = b;
    if (x->score != y->score) return y->score - x->score;
    if (x->kev != y->kev) return y->kev - x->kev;
    return (y->publie > x->publie) - (y->publie < x->publie);
}

void donnees_recalculer(modele_t *m)
{
    g_now = (long)maintenant();
    m->kev_dans_voies = 0;
    for (int os = 0; os < NL; os++) {
        for (int i = 0; i < m->n[os]; i++) {
            m->f[os][i].score = (short)score_de(&m->f[os][i]);
            if (m->f[os][i].kev) m->kev_dans_voies++;
        }
        qsort(m->f[os], (size_t)m->n[os], sizeof(faille_t), cmp_faille);
    }
    for (int i = 0; i < m->nh; i++)
        for (int j = i + 1; j < m->nh; j++)
            if (m->h[j].t > m->h[i].t) { hack_t tmp = m->h[i]; m->h[i] = m->h[j]; m->h[j] = tmp; }
}

/* ------------------------------------------------------------------ */
/* Construit le modèle à partir des fichiers présents dans un dossier. */
/* ------------------------------------------------------------------ */
static int construire(modele_t *m, const char *dossier, const modele_t *avant)
{
    memset(T.f, 0, sizeof T.f);
    memset(T.n, 0, sizeof T.n);
    memset(T.recentes, 0, sizeof T.recentes);
    T.kev_total = T.kev_ajout_auj = T.kev_ajout_7j = 0;
    T.nh = 0;
    T.attaques_24h = T.victimes_7j = T.kev_dans_voies = 0;

    char chemin[512], *buf = NULL;
    size_t n = 0;
    long now = (long)maintenant();
    int eu = 0;

    static const char *noms[NL] = { "nvd_win.json", "nvd_mac.json", "nvd_linux.json" };
    for (int os = 0; os < NL; os++) {
        snprintf(chemin, sizeof chemin, "%s/%s", dossier, noms[os]);
        if (lire_fichier(chemin, &buf, &n)) {
            if (parse_nvd(&T, buf, n, os, now)) eu = 1;
            g_free(buf);
            buf = NULL;
        }
        /* conserve la voie précédente si le fichier manque */
        if (!T.n[os] && avant) {
            T.n[os] = avant->n[os];
            memcpy(T.f[os], avant->f[os], sizeof(faille_t) * (size_t)avant->n[os]);
            T.recentes[os] = avant->recentes[os];
        }
    }

    snprintf(chemin, sizeof chemin, "%s/kev.json", dossier);
    if (lire_fichier(chemin, &buf, &n)) {
        if (parse_kev(&T, buf, n, now)) eu = 1;
        g_free(buf);
        buf = NULL;
    } else if (avant) {
        T.kev_total = avant->kev_total;
        T.kev_ajout_auj = avant->kev_ajout_auj;
        T.kev_ajout_7j = avant->kev_ajout_7j;
    }

    snprintf(chemin, sizeof chemin, "%s/epss.json", dossier);
    if (lire_fichier(chemin, &buf, &n)) {
        parse_epss(&T, buf, n);
        T.maj_epss = mtime_fichier(chemin);
        g_free(buf);
        buf = NULL;
    }

    snprintf(chemin, sizeof chemin, "%s/hacks.json", dossier);
    if (lire_fichier(chemin, &buf, &n)) {
        parse_hacks(&T, buf, n, now);
        T.maj_hacks = mtime_fichier(chemin);
        g_free(buf);
        buf = NULL;
    } else if (avant) {
        T.nh = avant->nh;
        memcpy(T.h, avant->h, sizeof(hack_t) * (size_t)avant->nh);
        T.attaques_24h = avant->attaques_24h;
        T.victimes_7j = avant->victimes_7j;
        T.maj_hacks = avant->maj_hacks;
    }

    donnees_recalculer(&T);

    /* marque les arrivées par rapport au modèle précédent (jamais au premier chargement) */
    int avant_total = 0;
    if (avant) for (int os = 0; os < NL; os++) avant_total += avant->n[os];
    if (avant && avant_total > 0) {
        for (int os = 0; os < NL; os++)
            for (int i = 0; i < T.n[os]; i++) {
                T.f[os][i].nouvelle = 1;
                for (int j = 0; j < avant->n[os]; j++)
                    if (!strcmp(avant->f[os][j].id, T.f[os][i].id)) { T.f[os][i].nouvelle = 0; break; }
            }
    }

    /* conserve les compteurs de transport accumulés par l'appelant */
    T.req_ok = m->req_ok;
    T.req_ko = m->req_ko;
    T.ko_recu = m->ko_recu;
    T.latence_ms = m->latence_ms;
    T.live = m->live;
    T.cycle = m->cycle;
    T.etat[0] = 0;
    snprintf(T.etat, sizeof T.etat, "%s", m->etat);

    char c1[512], c2[512], c3[512];
    snprintf(c1, sizeof c1, "%s/nvd_win.json", dossier);
    snprintf(c2, sizeof c2, "%s/nvd_mac.json", dossier);
    snprintf(c3, sizeof c3, "%s/nvd_linux.json", dossier);
    long d1 = mtime_fichier(c1), d2 = mtime_fichier(c2), d3 = mtime_fichier(c3);
    T.maj_failles = d1 > d2 ? (d1 > d3 ? d1 : d3) : (d2 > d3 ? d2 : d3);
    snprintf(chemin, sizeof chemin, "%s/kev.json", dossier);
    long dk = mtime_fichier(chemin);
    if (dk > T.maj_failles) T.maj_failles = dk;

    *m = T;
    return eu;
}

/* Aperçu de 40 identifiants les plus prioritaires, pour EPSS. */
static void url_epss(char *url, size_t n, const modele_t *m)
{
    char ids[1200] = "";
    int pris = 0;
    /* parcours par priorité : les têtes de chaque voie d'abord */
    for (int rang = 0; rang < 60 && pris < 40; rang++)
        for (int os = 0; os < NL && pris < 40; os++) {
            if (rang >= m->n[os]) continue;
            const faille_t *f = &m->f[os][rang];
            if (f->epss > 0) continue;
            size_t l = strlen(ids);
            snprintf(ids + l, sizeof ids - l, "%s%s", l ? "," : "", f->id);
            pris++;
        }
    snprintf(url, n, "https://api.first.org/data/v1/epss?cve=%s&limit=100", ids);
}

/* ------------------------------------------------------------------ */
static void periode(char *dst, size_t n, int jours)
{
    time_t t = time(NULL) - (time_t)jours * 86400;
    struct tm tm;
    gmtime_r(&t, &tm);
    snprintf(dst, n, "%04d-%02d-%02dT%02d:%02d:%02d.000",
             tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
}

static void marquer_etat(modele_t *m, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m->etat, sizeof m->etat, fmt, ap);
    va_end(ap);
    utf8_nettoyer(m->etat);
}

void donnees_rafraichir_failles(modele_t *m)
{
    char dossier[400];
    donnees_chemins(dossier, sizeof dossier);
    SoupSession *s = session_obtenir();
    int ok = 0, total = 0;

    char debut[40], fin[40];
    periode(debut, sizeof debut, 30);
    periode(fin, sizeof fin, 0);

    static const char *noms[NL] = { "nvd_win.json", "nvd_mac.json", "nvd_linux.json" };
    static const char *cpes[NL] = {
        "cpe:2.3:o:microsoft:windows:-:*:*:*:*:*:*:*",
        "cpe:2.3:o:apple:macos:-:*:*:*:*:*:*:*",
        "cpe:2.3:o:linux:linux_kernel:-:*:*:*:*:*:*:*"
    };
    for (int os = 0; os < NL; os++) {
        char url[700];
        snprintf(url, sizeof url,
                 "https://services.nvd.nist.gov/rest/json/cves/2.0?virtualMatchString=%s"
                 "&pubStartDate=%s&pubEndDate=%s&resultsPerPage=2000", cpes[os], debut, fin);
        total++;
        ok += telecharger(url, dossier, noms[os], m, s);
    }

    total++;
    ok += telecharger("https://www.cisa.gov/sites/default/files/feeds/known_exploited_vulnerabilities.json",
                      dossier, "kev.json", m, s);

    m->live = ok > 0;
    m->cycle++;
    if (!construire(m, dossier, m)) marquer_etat(m, "aucune donnée exploitable");

    /* EPSS : une requête pour les têtes de liste */
    char url[1600];
    url_epss(url, sizeof url, m);
    if (strstr(url, "cve=?")) { /* rien à demander */ }
    else if (telecharger(url, dossier, "epss.json", m, s)) {
        char chemin[440];
        char *buf = NULL;
        size_t n = 0;
        snprintf(chemin, sizeof chemin, "%s/epss.json", dossier);
        if (lire_fichier(chemin, &buf, &n)) {
            g_now = (long)maintenant();
            parse_epss(m, buf, n);
            g_free(buf);
        }
        donnees_recalculer(m);
    }

    if (ok == total) marquer_etat(m, "synchronisé · %d sources sur %d", ok, total);
    else if (ok > 0) marquer_etat(m, "partiel · %d sources sur %d (cache conservé)", ok, total);
    else marquer_etat(m, "hors ligne · cache du %s", "précédent");
    m->req_ok = m->req_ok;
    snprintf(m->etat + strlen(m->etat), sizeof m->etat - strlen(m->etat),
             " · %d requêtes", total);
}

void donnees_rafraichir_hacks(modele_t *m)
{
    char dossier[400];
    donnees_chemins(dossier, sizeof dossier);
    SoupSession *s = session_obtenir();
    if (!telecharger("https://api.ransomware.live/v1/recentvictims", dossier, "hacks.json", m, s)) {
        marquer_etat(m, "attaques injoignables · cache conservé");
        return;
    }
    m->live = 1;
    m->cycle++;
    construire(m, dossier, m);
    marquer_etat(m, "attaques à jour · %d victimes publiées", m->nh);
}

int donnees_charger_cache(modele_t *m)
{
    char dossier[512];
    donnees_chemins(dossier, sizeof dossier);
    memset(m, 0, sizeof *m);
    m->live = 0;
    int r = construire(m, dossier, NULL);
    if (!r) marquer_etat(m, "aucun cache · lancer la synchronisation");
    else marquer_etat(m, "cache local");
    return r;
}

int donnees_charger_fixtures(modele_t *m, const char *dir)
{
    memset(m, 0, sizeof *m);
    m->live = 0;
    int r = construire(m, dir, NULL);
    marquer_etat(m, "jeu de test · %s", dir);
    return r;
}
