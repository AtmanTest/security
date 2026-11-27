/* json.c — lecteur JSON récursif descendant, DOM minimal.
 *
 * Suffisant pour les charges de l'API NVD, du catalogue KEV, d'EPSS et de
 * ransomware.live : objets, tableaux, chaînes échappées (dont \u0000-\uffff
 * avec paires de substitution), nombres, booléens et null.
 * Aucun état global, aucune allocation hors du tas, profondeur bornée.
 */
#include "json.h"

#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct jv {
    unsigned char type;      /* 'o' objet, 'a' tableau, 's' chaîne, 'n' nombre,
                              * 'b' booléen, 'z' null */
    char *cle;               /* clé quand ce nœud est membre d'un objet */
    char *s;                 /* valeur des chaînes */
    double num;
    struct jv *enfant;
    struct jv *suivant;
};

typedef struct {
    const char *p, *e;
    int err;
    int prof;
} cur_t;

static void sauter_esp(cur_t *c)
{
    while (c->p < c->e) {
        char k = *c->p;
        if (k == ' ' || k == '\t' || k == '\n' || k == '\r') c->p++;
        else break;
    }
}

static void tampon_ajout(char **b, size_t *n, size_t *cap, const char *s, size_t l)
{
    if (*n + l + 1 > *cap) {
        size_t nc = (*cap ? *cap * 2 : 64);
        while (nc < *n + l + 1) nc *= 2;
        char *nb = realloc(*b, nc);
        if (!nb) { free(*b); *b = NULL; *cap = 0; *n = 0; return; }
        *b = nb;
        *cap = nc;
    }
    memcpy(*b + *n, s, l);
    *n += l;
    (*b)[*n] = 0;
}

static void tampon_cp(char **b, size_t *n, size_t *cap, unsigned cp)
{
    char u[4];
    size_t l;
    if (cp < 0x80) { u[0] = (char)cp; l = 1; }
    else if (cp < 0x800) {
        u[0] = (char)(0xC0 | (cp >> 6));
        u[1] = (char)(0x80 | (cp & 0x3F));
        l = 2;
    } else if (cp < 0x10000) {
        u[0] = (char)(0xE0 | (cp >> 12));
        u[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        u[2] = (char)(0x80 | (cp & 0x3F));
        l = 3;
    } else {
        u[0] = (char)(0xF0 | (cp >> 18));
        u[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        u[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        u[3] = (char)(0x80 | (cp & 0x3F));
        l = 4;
    }
    tampon_ajout(b, n, cap, u, l);
}

static int hex4(const char *p, unsigned *out)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char k = p[i];
        v <<= 4;
        if (k >= '0' && k <= '9') v |= (unsigned)(k - '0');
        else if (k >= 'a' && k <= 'f') v |= (unsigned)(k - 'a' + 10);
        else if (k >= 'A' && k <= 'F') v |= (unsigned)(k - 'A' + 10);
        else return 0;
    }
    *out = v;
    return 1;
}

/* Lit une chaîne, le pointeur étant sur le guillemet ouvrant. */
static char *lire_chaine(cur_t *c)
{
    if (c->p >= c->e || *c->p != '"') { c->err = 1; return NULL; }
    c->p++;
    char *b = NULL;
    size_t n = 0, cap = 0;
    tampon_ajout(&b, &n, &cap, "", 0);

    while (c->p < c->e) {
        unsigned char k = (unsigned char)*c->p++;
        if (k == '"') return b;
        if (k == '\\') {
            if (c->p >= c->e) break;
            char esc = *c->p++;
            switch (esc) {
            case '"': tampon_ajout(&b, &n, &cap, "\"", 1); break;
            case '\\': tampon_ajout(&b, &n, &cap, "\\", 1); break;
            case '/': tampon_ajout(&b, &n, &cap, "/", 1); break;
            case 'b': tampon_ajout(&b, &n, &cap, "\b", 1); break;
            case 'f': tampon_ajout(&b, &n, &cap, "\f", 1); break;
            case 'n': tampon_ajout(&b, &n, &cap, "\n", 1); break;
            case 'r': tampon_ajout(&b, &n, &cap, "\r", 1); break;
            case 't': tampon_ajout(&b, &n, &cap, "\t", 1); break;
            case 'u': {
                unsigned cp;
                if (c->e - c->p < 4 || !hex4(c->p, &cp)) { c->err = 1; free(b); return NULL; }
                c->p += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && c->e - c->p >= 6 &&
                    c->p[0] == '\\' && c->p[1] == 'u') {
                    unsigned lo;
                    if (hex4(c->p + 2, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        c->p += 6;
                    }
                }
                tampon_cp(&b, &n, &cap, cp);
                break;
            }
            default:
                c->err = 1;
                free(b);
                return NULL;
            }
            if (!b) { c->err = 1; return NULL; }
        } else if (k < 0x20) {
            c->err = 1;
            free(b);
            return NULL;
        } else {
            /* octet UTF-8 recopié tel quel */
            char ch = (char)k;
            tampon_ajout(&b, &n, &cap, &ch, 1);
            if (!b) { c->err = 1; return NULL; }
        }
    }
    c->err = 1;
    free(b);
    return NULL;
}

static jv *noeud(unsigned char type)
{
    jv *v = calloc(1, sizeof *v);
    if (v) v->type = type;
    return v;
}

static jv *lire_valeur(cur_t *c)
{
    sauter_esp(c);
    if (c->p >= c->e) { c->err = 1; return NULL; }
    if (++c->prof > 64) { c->err = 1; return NULL; }

    jv *v = NULL;
    char k = *c->p;

    if (k == '{' || k == '[') {
        int obj = (k == '{');
        c->p++;
        v = noeud(obj ? 'o' : 'a');
        jv *dernier = NULL;
        sauter_esp(c);
        if (c->p < c->e && *c->p == (obj ? '}' : ']')) { c->p++; c->prof--; return v; }
        for (;;) {
            sauter_esp(c);
            jv *membre = NULL;
            if (obj) {
                if (c->p >= c->e || *c->p != '"') { c->err = 1; break; }
                char *cle = lire_chaine(c);
                if (!cle) break;
                sauter_esp(c);
                if (c->p >= c->e || *c->p != ':') { free(cle); c->err = 1; break; }
                c->p++;
                membre = lire_valeur(c);
                if (!membre) { free(cle); break; }
                membre->cle = cle;
            } else {
                membre = lire_valeur(c);
                if (!membre) break;
            }
            if (dernier) dernier->suivant = membre;
            else v->enfant = membre;
            dernier = membre;

            sauter_esp(c);
            if (c->p < c->e && *c->p == ',') { c->p++; continue; }
            if (c->p < c->e && *c->p == (obj ? '}' : ']')) { c->p++; break; }
            c->err = 1;
            break;
        }
    } else if (k == '"') {
        char *s = lire_chaine(c);
        if (!s) return NULL;
        v = noeud('s');
        if (!v) { free(s); return NULL; }
        v->s = s;
    } else if (!strncmp(c->p, "true", (size_t)(c->e - c->p) < 4 ? (size_t)(c->e - c->p) : 4)) {
        c->p += 4;
        v = noeud('b');
        if (v) v->num = 1;
    } else if (!strncmp(c->p, "false", (size_t)(c->e - c->p) < 5 ? (size_t)(c->e - c->p) : 5)) {
        c->p += 5;
        v = noeud('b');
    } else if (!strncmp(c->p, "null", (size_t)(c->e - c->p) < 4 ? (size_t)(c->e - c->p) : 4)) {
        c->p += 4;
        v = noeud('z');
    } else {
        char *fin = NULL;
        double d = strtod(c->p, &fin);
        if (!fin || fin == c->p || fin > c->e) { c->err = 1; return NULL; }
        c->p = fin;
        v = noeud('n');
        if (v) v->num = d;
    }

    c->prof--;
    if (!v || c->err) { jv_free(v); return NULL; }
    return v;
}

jv *jv_parse(const char *s, size_t n)
{
    if (!s || !n) return NULL;
    /* strtod suit la locale : sous fr_FR, « 2.5 » s'arrête à « 2 » et tout le
     * document échoue. Le parseur se place en C, quel que soit l'appelant. */
    setlocale(LC_NUMERIC, "C");
    cur_t c = { s, s + n, 0, 0 };
    jv *v = lire_valeur(&c);
    if (!v || c.err) { jv_free(v); return NULL; }
    return v;
}

void jv_free(jv *v)
{
    while (v) {
        jv *s = v->suivant;
        jv_free(v->enfant);
        free(v->cle);
        free(v->s);
        free(v);
        v = s;
    }
}

jv *jv_premier(const jv *v) { return v ? v->enfant : NULL; }
jv *jv_suivant(const jv *v) { return v ? v->suivant : NULL; }
const char *jv_cle(const jv *v) { return v && v->cle ? v->cle : ""; }

jv *jv_get(const jv *o, const char *cle)
{
    if (!o || o->type != 'o' || !cle) return NULL;
    for (jv *e = o->enfant; e; e = e->suivant)
        if (e->cle && !strcmp(e->cle, cle)) return e;
    return NULL;
}

jv *jv_at(const jv *v, int i)
{
    if (!v || (v->type != 'a' && v->type != 'o') || i < 0) return NULL;
    for (jv *e = v->enfant; e; e = e->suivant)
        if (i-- == 0) return e;
    return NULL;
}

int jv_len(const jv *v)
{
    int n = 0;
    if (!v) return 0;
    for (jv *e = v->enfant; e; e = e->suivant) n++;
    return n;
}

int jv_obj(const jv *v) { return v && v->type == 'o'; }
int jv_arr(const jv *v) { return v && v->type == 'a'; }
const char *jv_str(const jv *v) { return (v && v->type == 's' && v->s) ? v->s : ""; }
double jv_num(const jv *v, double defaut) { return (v && (v->type == 'n' || v->type == 'b')) ? v->num : defaut; }

jv *jv_ch(const jv *v, const char *c1, const char *c2, const char *c3)
{
    jv *r = (jv *)v;
    if (c1) r = jv_get(r, c1);
    if (r && c2) r = jv_get(r, c2);
    if (r && c3) r = jv_get(r, c3);
    return r;
}
