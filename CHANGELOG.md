# Journal des versions

## 1.0.1 — 27/11/2026

- Marquise des dernières failles : fondu aux deux extrémités (le texte coupé au
  milieu d'un mot se lisait comme un défaut).
- Parseur JSON : se place en locale C, sinon `strtod` lit « 2.5 » comme « 2 » et
  toute la collecte échoue sous locale française (les trois voies restaient
  vides dans la fenêtre alors que `--info` lisait très bien le cache).
- Répartition par gravité : les entrées sans CVSS (KEV) sont comptées à part au
  lieu de gonfler la classe « faible ».
- Mode compact sous 780 px de large : une voie à la fois, rotation de 16 s ; la
  colonne hacks disparaît sous 1 200 px (touche `h`).
- Cadence pilotée par le temps CPU réel (`/proc/self/stat`) au lieu d'une
  horloge fixe.

## 1.0.0 — 27/11/2026

Première livraison du mur.

- Trois voies en défilement continu : Windows, macOS, Linux. Cartes de faille
  avec identifiant CVE, priorité 0-100, gravité CVSS, éditeur/produit, EPSS,
  marques **EXPLOITÉE** (CISA KEV) et **RANÇON**, et **NOUVEAU** pour les
  arrivées depuis la synchronisation précédente.
- Panneau **HACKS EN COURS** : victimes publiées par les groupes de
  rançongiciel, heure, pays, groupe, secteur ; les deux dernières heures sont
  marquées.
- En-tête : catalogue KEV, CVE des 30 derniers jours, attaques des 24 h,
  victimes de la page, répartition par gravité, état et fraîcheur des quatre
  sources, horloge.
- Marquise des dernières failles, compteurs de transport (requêtes, octets,
  latence) et état de synchronisation.
- Vues : mur, chaque voie isolée en fiches détaillées, hacks isolés, méthode et
  sources, aide et légende, fiche d'une faille.
- Données réelles uniquement : CISA KEV, NIST NVD (CPE système), FIRST EPSS,
  ransomware.live ; cache local, collecte en tâche de fond, aucune valeur
  simulée, « n.d. » quand la source ne publie pas.
- Modes hors écran : `--shot`, `--info`, `--autotest`, `--bench`, `--live`.
- Suite `tests/run.sh` : compilation, autotest, bornes, recoupement KEV en
  Python, sept rendus, preuve au pixel de l'accent, de la différence entre vues
  et du défilement, rendus en tailles réduites, locale française.
