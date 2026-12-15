#!/bin/bash
# Deja el dictado de AI Square corriendo solo en segundo plano en la Mac (se inicia al abrir sesión).
#   bash tools/dictado_mac_autoinicio.sh instalar [--modelo base] [--enter]
#   bash tools/dictado_mac_autoinicio.sh estado | log | quitar
set -e
AQUI="$(cd "$(dirname "$0")" && pwd)"
DEST="$HOME/Library/Application Support/AI Square/dictado"
PLIST="$HOME/Library/LaunchAgents/com.aisquare.dictado.plist"
LOG="$HOME/Library/Logs/ai-square-dictado.log"
ETQ="com.aisquare.dictado"

case "$1" in
instalar)
  shift
  mkdir -p "$DEST" "$HOME/Library/LaunchAgents"
  cp "$AQUI/dictado.py" "$AQUI/requirements-dictado.txt" "$DEST/"
  [ -x "$DEST/venv/bin/python" ] || python3 -m venv "$DEST/venv"
  "$DEST/venv/bin/pip" install -q -r "$DEST/requirements-dictado.txt"
  PY="$("$DEST/venv/bin/python" -c 'import os,sys;print(os.path.realpath(sys.executable))')"
  ARGS=""
  for a in "$@"; do ARGS="$ARGS    <string>$a</string>
"; done
  cat > "$PLIST" <<PL
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>Label</key><string>$ETQ</string>
  <key>ProgramArguments</key><array>
    <string>$DEST/venv/bin/python</string>
    <string>$DEST/dictado.py</string>
$ARGS  </array>
  <key>EnvironmentVariables</key><dict><key>HF_HUB_DISABLE_XET</key><string>1</string><key>PYTHONUNBUFFERED</key><string>1</string></dict>
  <key>RunAtLoad</key><true/>
  <key>KeepAlive</key><true/>
  <key>ThrottleInterval</key><integer>10</integer>
  <key>StandardOutPath</key><string>$LOG</string>
  <key>StandardErrorPath</key><string>$LOG</string>
</dict></plist>
PL
  launchctl bootout "gui/$(id -u)/$ETQ" 2>/dev/null || true
  launchctl bootstrap "gui/$(id -u)" "$PLIST"
  echo "Listo: el dictado corre solo y arranca al abrir sesión."
  echo
  echo "Una sola vez, en Ajustes del Sistema > Privacidad y seguridad, activá este programa en:"
  echo "  - Accesibilidad (para pegar el texto)"
  echo "  - Bluetooth"
  echo "  Programa: $PY"
  echo "  (en la lista usá '+' y, en el selector, Cmd+Shift+G para pegar esa ruta)"
  echo "Log: $LOG"
  ;;
estado) launchctl print "gui/$(id -u)/$ETQ" 2>/dev/null | grep -E "state|pid|last exit" || echo "no está instalado"; tail -5 "$LOG" 2>/dev/null ;;
log) tail -f "$LOG" ;;
quitar)
  launchctl bootout "gui/$(id -u)/$ETQ" 2>/dev/null || true
  rm -f "$PLIST"; echo "Quitado. (Queda la carpeta '$DEST'; borrala si no la querés.)" ;;
*) sed -n 2,5p "$0"; exit 1 ;;
esac
