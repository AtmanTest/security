#!/bin/sh
# relancer.sh — tue l'instance ouverte puis relance le binaire installé.
# Mono-instance : sans cette étape, un second lancement ne fait que ramener
# l'ancienne fenêtre, et on croit avoir livré la nouvelle version.
set -u
BIN="${1:-$HOME/.local/bin/security}"
APP="security"

pid=$(pgrep -x "$APP" | head -1)
if [ -n "${pid:-}" ]; then
    env_wayland=$(tr '\0' '\n' < "/proc/$pid/environ" 2>/dev/null | grep -E '^(WAYLAND_DISPLAY|XDG_RUNTIME_DIR|DBUS_SESSION_BUS_ADDRESS|DISPLAY|HOME)=' || true)
    echo "== instance $pid trouvée, environnement récupéré"
    kill "$pid" 2>/dev/null || true
    for _ in 1 2 3 4 5 6 7 8 9 10; do
        pgrep -x "$APP" >/dev/null || break
        sleep 0.2
    done
    pgrep -x "$APP" >/dev/null && kill -9 "$pid" 2>/dev/null
    # relance avec l'environnement de la session graphique
    ( export $(echo "$env_wayland" | tr '\n' ' ') 2>/dev/null; nohup "$BIN" >/tmp/security.log 2>&1 & )
else
    echo "== aucune instance, lancement"
    nohup "$BIN" >/tmp/security.log 2>&1 &
fi
sleep 1.5
if pgrep -x "$APP" >/dev/null; then
    echo "== en marche : $(pgrep -x "$APP" | tr '\n' ' ')"
else
    echo "== ÉCHEC du lancement, voir /tmp/security.log"
    tail -20 /tmp/security.log 2>/dev/null
    exit 1
fi
