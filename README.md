# SECURITY — mur de veille des failles

Application GTK4/C pour le poste : un mur qui défile en continu, avec les
failles **exploitées** et **récentes** de Windows, macOS et Linux, et le flux
des attaques revendiquées en cours.

Rien n'est simulé. Chaque chiffre vient d'une source publique, et chaque panneau
dit d'où il vient et de quand il date.

## Sources

| # | Source | Ce qu'elle apporte | Fraîcheur |
|---|--------|--------------------|-----------|
| 1 | **CISA KEV** (`known_exploited_vulnerabilities.json`) | vulnérabilités exploitées dans la nature, avec la date d'ajout, la campagne rançongiciel connue, les CWE | quotidienne |
| 2 | **NIST NVD** (`services.nvd.nist.gov/rest/json/cves/2.0`) | CVE publiées sur 30 jours, filtrées par CPE système (`microsoft:windows`, `apple:macos`, `linux:linux_kernel`), score CVSS | continue |
| 3 | **FIRST EPSS** (`api.first.org/data/v1/epss`) | probabilité d'exploitation à 30 jours, demandée pour les 40 têtes de liste | quotidienne |
| 4 | **ransomware.live** (`/v1/recentvictims`) | victimes publiées par les groupes de rançongiciel — les « hacks en cours » | continue |

Les réponses sont mises en cache dans `~/.local/share/security/cache/` : la
fenêtre s'ouvre immédiatement sur la dernière collecte, puis se synchronise en
tâche de fond (failles toutes les 10 min, attaques toutes les 2 min). Une source
injoignable **conserve** ses données précédentes et l'en-tête l'écrit.

## Priorité (0-100)

```
score = 40 × exploité (KEV)
      + 12 × campagne rançongiciel
      + 28 × CVSS / 10
      + 10 × EPSS
      + 10 × récence (demi-vie 25 jours, comptée depuis l'entrée KEV)
```

Les trois voies sont triées par ce score. La vue **MÉTHODE** (`m`) affiche la
formule, les URL exactes, le top 3 courant et les limites.

## Touches

| Touche | Effet |
|--------|-------|
| `espace` | figer / relancer le défilement |
| `1` `2` `3` | isoler Windows, macOS ou Linux (fiches détaillées) |
| `h` | isoler les hacks en cours |
| `0` | revenir au mur |
| `m` | méthode, sources, formules, limites |
| `?` | aide et légende |
| clic / `entrée` | fiche d'une faille |
| `r` | resynchroniser maintenant |
| `f` / `F11` | plein écran |
| `↑` `↓` | défiler à la main |
| `q` | quitter |

## Construire et tester

```sh
make                          # binaire
./tests/run.sh                # régression (hors ligne, jeu de test figé)
./build.sh                    # installe binaire, icône et entrée de menu
./tools/relancer.sh           # tue l'instance ouverte et relance le binaire installé
```

Modes sans écran :

```sh
./security --info                        # résumé texte des données chargées
./security --shot mur.png --size 1920x1200 --vue 0
./security --bench 120                   # coût par image hors écran
./security --live --info                 # force une collecte réseau
SECURITY_FIXTURES=tests/fixtures ./security --autotest
```

La cadence n'est pas fixe : le programme mesure son temps CPU réel
(`/proc/self/stat`, toutes les deux secondes) et espace les images pour rester
autour d'un tiers d'un cœur, entre 24 et 7 images/s. Sur ce poste, une image
plein écran en 2028x1225 coûte ~45 ms au compositeur même pour un rectangle
uni : c'est le plafond matériel, pas le dessin. `SECURITY_SANS` est un masque de
bissection du coût par bloc (1 voies, 2 hacks, 4 marquise, 8 en-tête, 16 pied,
32 dégradés, 64 cartes, 128 texte des cartes) ; `SECURITY_DEBUG=1` affiche la
cadence retenue sur la sortie d'erreur.

## Ce que le mur ne dit pas

- Les voies couvrent l'**écosystème** de chaque système (éditeur Microsoft,
  éditeur Apple, noyau et distributions) : 575 entrées KEV sur 1 808 sont dans
  ce périmètre, le reste vise des applications serveur, routeurs et appliances.
- EPSS n'est demandé que pour 40 identifiants ; les autres restent « n.d. »,
  jamais à zéro.
- `ransomware.live` ne publie qu'une page de 100 victimes : le compteur est un
  compte de page, pas un total mondial.
- KEV et NVD se publient en heures ; le mur est vivant par sa **collecte**
  (réseau, compteurs, arrivées marquées), pas par la parution des CVE.
- Un CVE sans score CVSS affiche « n.d. » : l'absence de note n'est pas une
  gravité nulle. Une faille exploitée sans note est tracée en rouge.

## Auteur

Taz — [@paristzou](https://instagram.com/paristzou) · juste pour les filles.
