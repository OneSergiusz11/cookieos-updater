#!/bin/bash
# CookieOS Updater (GTK4) — build & install
# Uruchom: sudo bash build-and-install.sh
set -e
cd "$(dirname "$0")"

PKG="cookieos-updater"
VER="1.0.0"
ARCH="amd64"
DEB="${PKG}_${VER}_${ARCH}.deb"

RED='\033[0;31m'; GREEN='\033[0;32m'; YELLOW='\033[1;33m'
BLUE='\033[0;34m'; BOLD='\033[1m'; NC='\033[0m'

log()  { echo -e "${BLUE}[*]${NC} $*"; }
ok()   { echo -e "${GREEN}[✓]${NC} $*"; }
fail() { echo -e "${RED}[✗]${NC} $*" >&2; exit 1; }

echo -e "${BOLD}"
echo "  ╔═══════════════════════════════════════════╗"
echo "  ║  CookieOS Updater GTK4 — Build & Install  ║"
echo "  ╚═══════════════════════════════════════════╝"
echo -e "${NC}"

[[ $EUID -ne 0 ]] && fail "Uruchom jako root: sudo bash $0"

# ── 1. Zależności ──────────────────────────────────────────────────────────────
log "Instaluję zależności..."
apt-get update -qq
apt-get install -y --no-install-recommends \
    cmake build-essential pkg-config \
    libgtk-4-dev libcurl4-openssl-dev \
    libjson-glib-dev \
    libarchive-dev \
    fakeroot dpkg-dev
ok "Zależności OK"

# ── 2. Kompilacja ──────────────────────────────────────────────────────────────
log "Kompiluję..."
BUILD=$(mktemp -d)
cmake -S . -B "$BUILD" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -Wno-dev \
    2>&1 | grep -v "^--" || true
cmake --build "$BUILD" --parallel "$(nproc)"
ok "Kompilacja OK"

# ── 3. Pakuj .deb ──────────────────────────────────────────────────────────────
log "Pakuję .deb..."
STAGE=$(mktemp -d)
install -Dm755 "$BUILD/cookieos-updater"       "$STAGE/usr/bin/cookieos-updater"
install -Dm644 debian/cookieos-updater.desktop "$STAGE/usr/share/applications/cookieos-updater.desktop"
install -dm755                                  "$STAGE/etc/cookieos-updater/cache"
install -dm755                                  "$STAGE/var/log/cookieos-updater"

mkdir -p "$STAGE/DEBIAN"
SIZE=$(du -sk "$STAGE/usr" | awk '{print $1}')

cat > "$STAGE/DEBIAN/control" << CTRL
Package: $PKG
Version: $VER
Architecture: $ARCH
Maintainer: CookieOS Team <dev@cookieos.org>
Depends: libgtk-4-1 | libgtk-4-1t64, libjson-glib-1.0-0 | libjson-glib-1.0-0t64, libarchive13 | libarchive13t64, libcurl4 | libcurl4t64
Installed-Size: $SIZE
Section: admin
Priority: optional
Description: CookieOS Graphical System Updater (GTK4)
 Graficzne narzędzie GTK4 do aktualizacji CookieOS z GitHub Releases.
 Pobiera update.tar.gz, weryfikuje, rozpakowuje i instaluje.
 .
 Logi: /var/log/cookieos-updater/updater.log (rotacja 512KB).
 Cache: /etc/cookieos-updater/cache/
CTRL

cat > "$STAGE/DEBIAN/postinst" << 'P'
#!/bin/bash
set -e
case "$1" in configure)
    mkdir -p /etc/cookieos-updater/cache
    mkdir -p /var/log/cookieos-updater
    chmod 755 /var/log/cookieos-updater /etc/cookieos-updater
    update-desktop-database /usr/share/applications/ 2>/dev/null || true
    echo "cookieos-updater zainstalowany."
    echo "Uruchomienie: cookieos-updater"
    echo "Log: /var/log/cookieos-updater/updater.log"
;; esac
exit 0
P
chmod 755 "$STAGE/DEBIAN/postinst"

cat > "$STAGE/DEBIAN/postrm" << 'P'
#!/bin/bash
set -e
case "$1" in purge)
    rm -rf /etc/cookieos-updater /var/log/cookieos-updater
;; esac
exit 0
P
chmod 755 "$STAGE/DEBIAN/postrm"

printf '#!/bin/bash\nset -e\nexit 0\n' > "$STAGE/DEBIAN/prerm"
chmod 755 "$STAGE/DEBIAN/prerm"

(cd "$STAGE" && find . -type f ! -path './DEBIAN/*' | sort | xargs md5sum > DEBIAN/md5sums)
fakeroot dpkg-deb --build "$STAGE" "./$DEB"
rm -rf "$BUILD" "$STAGE"
ok "Paczka: ./$DEB"

# ── 4. Instalacja ──────────────────────────────────────────────────────────────
log "Instaluję..."
dpkg -i "./$DEB"

echo ""
echo -e "${GREEN}${BOLD}=== Gotowe! ===${NC}"
echo -e "  Uruchomienie : ${BOLD}cookieos-updater${NC}"
echo -e "  Log          : ${BOLD}/var/log/cookieos-updater/updater.log${NC}"
echo -e "  Cache        : ${BOLD}/etc/cookieos-updater/cache/${NC}"
