#!/bin/sh
# Compila o k617ctl e gera o pacote em dist/:
#   dist/k617-teclado_<versão>_amd64.deb   e   dist/k617ctl (executável avulso)
# Precisa de gcc (com a libc estática, pacote libc6-dev), python3 e dpkg-deb.
set -e
cd "$(dirname "$0")"
V=$(sed -n 's/^#define VERSION "\(.*\)"/\1/p' k617ctl.c)
[ -n "$V" ] || { echo "Versão não encontrada em k617ctl.c" >&2; exit 1; }
mkdir -p dist
python3 embed_html.py
gcc -O2 -Wall -static -o dist/k617ctl k617ctl.c
strip dist/k617ctl

P=$(mktemp -d)/k617-teclado_${V}_amd64
mkdir -p "$P/DEBIAN" "$P/usr/bin" "$P/usr/lib/udev/rules.d" "$P/usr/share/applications" \
         "$P/usr/share/icons/hicolor/scalable/apps" "$P/usr/share/doc/k617-teclado"
install -m 0755 dist/k617ctl "$P/usr/bin/k617ctl"
install -m 0644 k617ctl.svg "$P/usr/share/icons/hicolor/scalable/apps/k617ctl.svg"
install -m 0644 deb/70-k617ctl.rules "$P/usr/lib/udev/rules.d/70-k617ctl.rules"
install -m 0644 deb/k617ctl.desktop "$P/usr/share/applications/k617ctl.desktop"
install -m 0644 README.md "$P/usr/share/doc/k617-teclado/README.md"
install -m 0644 deb/copyright "$P/usr/share/doc/k617-teclado/copyright"
install -m 0755 deb/postinst deb/postrm "$P/DEBIAN/"
SIZE=$(du -sk --exclude=DEBIAN "$P" | cut -f1)
sed -e "s/@VERSION@/$V/" -e "s/@SIZE@/$SIZE/" deb/control.in > "$P/DEBIAN/control"
(cd "$P" && find usr -type f -exec md5sum {} + > DEBIAN/md5sums)
dpkg-deb -Zxz --root-owner-group --build "$P" dist >/dev/null
rm -rf "$(dirname "$P")"
echo "Gerado: dist/k617-teclado_${V}_amd64.deb e dist/k617ctl ($V)"
