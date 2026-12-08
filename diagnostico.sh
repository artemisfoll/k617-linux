#!/bin/bash
# Diagnóstico do K617 Teclado: junta as informações em diagnostico.txt, na mesma pasta do script.
# Uso: bash diagnostico.sh   (só lê informações; no fim abre a interface pelo terminal)
dir="$(cd "$(dirname "$0")" && pwd)"
out="$dir/diagnostico.txt"
{
  echo "== data: $(date)"
  echo "== sessão: $XDG_SESSION_TYPE $XDG_CURRENT_DESKTOP  runtime=$XDG_RUNTIME_DIR  uid=$(id -u)  home=$HOME"
  echo "XDG_DATA_HOME=$XDG_DATA_HOME"
  echo "XDG_DATA_DIRS=$XDG_DATA_DIRS"
  echo "== pacote"; dpkg-query -W -f='${Version} ${Status}\n' k617-teclado 2>&1
  echo "== programas k617ctl"; type -a k617ctl 2>&1
  for b in /usr/bin/k617ctl /usr/local/bin/k617ctl "$HOME/.local/bin/k617ctl"; do
    [ -e "$b" ] && echo "$b -> $("$b" version 2>&1)"
  done
  echo "== apps que o sistema enxerga com K617 (id | arquivo | comando)"
  /usr/bin/python3 - <<'EOF'
try:
    import gi
except ImportError:
    raise SystemExit('(python3-gi não instalado: pulei esta parte)')
gi.require_version('Gio', '2.0')
from gi.repository import Gio
for a in Gio.AppInfo.get_all():
    t = ((a.get_name() or '') + ' ' + (a.get_commandline() or '')).lower()
    if 'k617' in t:
        print(a.get_id(), '|', a.get_filename(), '|', a.get_commandline(), '| no menu:', a.should_show())
for i in ('k617ctl.desktop',):
    a = Gio.DesktopAppInfo.new(i)
    print('resolve', i, '->', a.get_filename() if a else None)
EOF
  echo "== arquivos .desktop que citam k617"
  for d in "$HOME/.local" "$HOME/.config" "$HOME/Desktop" "$HOME/Área de Trabalho" "$HOME/.gnome" \
           /usr/share/applications /usr/local/share/applications /var/lib/snapd/desktop/applications \
           /var/lib/flatpak/exports/share/applications; do
    [ -e "$d" ] && find "$d" -maxdepth 6 \( -name '*.desktop' -o -name '*.desktop.*' \) -print0 2>/dev/null \
      | xargs -0 -r grep -il k617 2>/dev/null | while read -r f; do echo "--- $f"; ls -l "$f"; grep -E '^(Name|Exec|Icon)=' "$f"; done
  done
  echo "== favoritos da dock"; gsettings get org.gnome.shell favorite-apps 2>&1
  echo "== atalhos"
  for f in "$HOME/.local/share/applications/k617ctl.desktop" /usr/share/applications/k617ctl.desktop; do
    [ -e "$f" ] && { echo "--- $f"; cat "$f"; }
  done
  echo "== processos k617ctl"; pgrep -a k617ctl || echo nenhum
  echo "== porta 17617"; ss -ltnp 2>/dev/null | grep 17617 || echo livre
  echo "== regras udev"; ls -l /etc/udev/rules.d/*k617* /usr/lib/udev/rules.d/*k617* 2>&1
  echo "== log da sessão (últimos 20 min)"
  journalctl --user --since "-20 min" --no-pager 2>/dev/null | grep -iE "k617" | tail -30
  echo "== abrindo a interface pelo terminal (8 s)"
} > "$out" 2>&1

nohup /usr/bin/k617ctl gui > "$dir/gui-saida.txt" 2>&1 &
pid=$!
sleep 8
{
  cat "$dir/gui-saida.txt"
  if kill -0 "$pid" 2>/dev/null; then echo "(servidor ainda rodando, pid $pid)"
  else wait "$pid"; echo "(servidor saiu, código $?)"; fi
  echo "== processos depois"; pgrep -a k617ctl
  pgrep -af -- "--app=http://127.0.0.1" | head -5
} >> "$out" 2>&1
echo "Pronto. Resultado salvo em $out"
