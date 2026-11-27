/* json.h — lecteur JSON minimaliste (DOM), sans dépendance externe. */
#ifndef JSON_H
#define JSON_H

#include <stddef.h>

typedef struct jv jv;

jv         *jv_parse(const char *s, size_t n);
void        jv_free(jv *v);

jv         *jv_get(const jv *o, const char *cle);   /* membre d'objet, NULL sinon */
jv         *jv_at(const jv *v, int i);              /* élément de tableau */
int         jv_len(const jv *v);                    /* nombre d'éléments/enfants */
int         jv_obj(const jv *v);
int         jv_arr(const jv *v);
const char *jv_str(const jv *v);                    /* "" si ce n'est pas une chaîne */
double      jv_num(const jv *v, double defaut);
const char *jv_cle(const jv *v);                    /* clé de ce membre */
jv         *jv_premier(const jv *v);                /* premier enfant */
jv         *jv_suivant(const jv *v);

/* Raccourcis pour les chemins simples : jv_ch(v, "cve", "id", NULL). */
jv         *jv_ch(const jv *v, const char *c1, const char *c2, const char *c3);

#endif
