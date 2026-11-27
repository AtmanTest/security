#!/bin/sh
# tests/run.sh — suite de régression de SECURITY.
# Rejouable hors ligne : jeu de test figé, aucun appel réseau, aucune fenêtre.
set -u
cd "$(dirname "$0")/.."
export SECURITY_FIXTURES="$PWD/tests/fixtures"
ok=0; ko=0
dire() { printf '%-46s %s\n' "$1" "$2"; }
verifie() { if [ "$1" = 0 ]; then ok=$((ok+1)); dire "$2" "ok"; else ko=$((ko+1)); dire "$2" "ÉCHEC"; fi; }

echo "== compilation"
make -B >/tmp/security-build.log 2>&1
verifie $? "compilation sans erreur"
[ -x ./security ] || { echo "binaire absent"; exit 1; }

echo "== invariants internes"
./security --autotest >/tmp/security-auto.log 2>&1
verifie $? "autotest (JSON, tri, bornes, UTF-8, dates)"

echo "== lecture des données"
./security --info >/tmp/security-info.log 2>&1
verifie $? "--info s'exécute"
grep -q "^n_win [1-9]" /tmp/security-info.log; verifie $? "voie Windows peuplée"
grep -q "^n_mac [1-9]" /tmp/security-info.log; verifie $? "voie macOS peuplée"
grep -q "^n_linux [1-9]" /tmp/security-info.log; verifie $? "voie Linux peuplée"
grep -q "^hacks [1-9]" /tmp/security-info.log; verifie $? "attaques en cours présentes"

python3 - <<'PY'
import re, sys
txt = open('/tmp/security-info.log').read()
def champ(n):
    m = re.search(rf'^{n} (-?\d+)$', txt, re.M)
    return int(m.group(1)) if m else None
err = []
for n in ('prio_win','prio_mac','prio_linux','prio_max'):
    v = champ(n)
    if v is None or not (0 <= v <= 100): err.append(f'{n}={v}')
if not (0 < champ('kev_total') < 100000): err.append('kev_total')
if champ('kev_dans_voies') > champ('kev_total'): err.append('kev_dans_voies')
for n in ('n_win','n_mac','n_linux'):
    if champ(n) is None or champ(n) > 560: err.append(n)
print('KO ' + ','.join(err) if err else 'ok')
sys.exit(1 if err else 0)
PY
verifie $? "bornes et cohérence des priorités"

# recoupement indépendant : la classification KEV est refaite en Python
python3 tools/recoupement.py tests/fixtures > /tmp/security-recoup.log 2>&1
verifie $? "recoupement KEV indépendant (Python)"
if [ -s /tmp/security-recoup.log ]; then cat /tmp/security-recoup.log; fi
attendu=$(sed -n 's/^kev_voies //p' /tmp/security-recoup.log)
obtenu=$(sed -n 's/^kev_dans_voies //p' /tmp/security-info.log)
[ -n "$attendu" ] && [ "$attendu" = "$obtenu" ]
verifie $? "kev_dans_voies = $attendu (attendu) / $obtenu (binaire)"

echo "== rendus hors écran"
for v in 0 1 2 3 4 5 6; do
    ./security --shot "/tmp/security-vue$v.png" --size 1920x1200 --vue $v >/dev/null 2>&1
    verifie $? "vue $v rendue"
    taille=$(stat -c%s "/tmp/security-vue$v.png" 2>/dev/null || echo 0)
    [ "$taille" -gt 40000 ]
    verifie $? "vue $v : PNG de $taille octets"
done

python3 tools/pngstat.py /tmp/security-vue0.png > /tmp/security-png.log
grep -q "size 1920x1200" /tmp/security-png.log; verifie $? "dimensions exactes 1920x1200"
acc=$(sed -n 's/^accent //p' /tmp/security-png.log)
[ "${acc:-0}" -gt 900 ]
verifie $? "accent cyan dessiné ($acc échantillons)"
lum=$(sed -n 's/^luminance //p' /tmp/security-png.log)
python3 -c "import sys; sys.exit(0 if 3 < float('${lum:-0}') < 60 else 1)"
verifie $? "luminance de fond sombre ($lum)"

python3 tools/pngstat.py --diff /tmp/security-vue0.png /tmp/security-vue5.png 200 1000 > /tmp/security-diff.log
d=$(sed -n 's/^diff //p' /tmp/security-diff.log)
[ "${d:-0}" -gt 20000 ]
verifie $? "vue méthode distincte du mur ($d pixels)"

# deux défilements différents doivent produire deux images différentes
./security --shot /tmp/security-a.png --size 1280x720 --vue 0 --avance 0 >/dev/null 2>&1
./security --shot /tmp/security-b.png --size 1280x720 --vue 0 --avance 40 >/dev/null 2>&1
python3 tools/pngstat.py --diff /tmp/security-a.png /tmp/security-b.png 240 600 > /tmp/security-diff2.log
d2=$(sed -n 's/^diff //p' /tmp/security-diff2.log)
[ "${d2:-0}" -gt 800 ]
verifie $? "le mur défile (2 états diffèrent de $d2 pixels)"

echo "== tailles et locales"
./security --shot /tmp/security-petit.png --size 1280x720 >/dev/null 2>&1
verifie $? "rendu 1280x720"
./security --shot /tmp/security-etroit.png --size 900x1200 >/dev/null 2>&1
verifie $? "rendu étroit 900x1200"
LC_ALL=fr_FR.UTF-8 ./security --info > /tmp/security-info-fr.log 2>&1
diff -q /tmp/security-info.log /tmp/security-info-fr.log >/dev/null
verifie $? "mêmes valeurs sous locale française"

echo "== interface"
command -v desktop-file-validate >/dev/null 2>&1
if [ $? = 0 ]; then
    desktop-file-validate org.taz.security.desktop 2>/tmp/security-desktop.log
    verifie $? "entrée .desktop valide"
fi
./security --version | grep -q "^SECURITY 1.0.0"
verifie $? "--version annonce 1.0.0"
grep -q 'APP_VERSION "1.0.0"' security.h && [ "$(cat VERSION)" = "1.0.0" ]
verifie $? "VERSION et APP_VERSION d'accord"

echo
echo "$ok ok, $ko ko"
[ "$ko" = 0 ]
