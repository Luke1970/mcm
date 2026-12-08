#!/bin/sh
# build-macos.sh - the macOS download ("make macos"), on a Mac with Homebrew:
#
#   brew install ncurses openssl@3 pkgconf
#
# ncurses and OpenSSL are linked in statically, so the program needs nothing
# from Homebrew on the Mac it runs on (it finds the terminal descriptions
# and trusted certificates of macOS itself). Built for the processor of
# this Mac (arm64: Apple silicon, x86_64: Intel) and its macOS version or
# later. Writes dist/mcm-VERSION-macos-ARCH.tar.gz and its SHA-256.
set -eu

B=$(brew --prefix)
NC=$B/opt/ncurses
SSL=$B/opt/openssl@3
for f in "$NC/lib/libncursesw.a" "$SSL/lib/libssl.a" "$SSL/lib/libcrypto.a"; do
	[ -f "$f" ] || { echo "$f not found: brew install ncurses openssl@3" >&2; exit 1; }
done

VERSION=$(sed -n 's/.*MCM_VERSION *"\(.*\)".*/\1/p' src/mcm.h)
ARCH=$(uname -m)
set -- CURSES_CFLAGS="-I$NC/include/ncursesw -I$NC/include" CURSES_LIBS="$NC/lib/libncursesw.a" \
	SSL_CFLAGS="-I$SSL/include -DMCM_STATIC" SSL_LIBS="$SSL/lib/libssl.a $SSL/lib/libcrypto.a"
make clean >/dev/null
make -j"$(sysctl -n hw.ncpu)" "$@"
make test "$@"
strip mcm
file mcm
otool -L mcm                      # only macOS's own libraries
vtool -show-build mcm 2>/dev/null | grep -E 'minos|platform' || true
./mcm --version

D=mcm-$VERSION-macos-$ARCH
T=$(mktemp -d)
mkdir -p "$T/$D/themes" dist
cp mcm README.md LICENSE "$T/$D/"
cp themes/*.theme "$T/$D/themes/"
cat > "$T/$D/INSTALL.txt" <<EOT
Mail Commander (mcm) $VERSION for macOS ($ARCH), one program.

Nothing else needs to be installed. A program downloaded with a web browser
is blocked by macOS (Gatekeeper) because it is not signed by Apple; allow
it once with:

    xattr -d com.apple.quarantine mcm

Run it from here in Terminal (or iTerm2):

    ./mcm

or install it (the themes go to /usr/local/share/mcm/themes):

    sudo mkdir -p /usr/local/bin /usr/local/share/mcm/themes
    sudo install -m 755 mcm /usr/local/bin/mcm
    sudo cp themes/*.theme /usr/local/share/mcm/themes/

Attachments and links open with the program macOS uses for them (open).
Programs mcm starts when installed: gpg (PGP, e.g. from Homebrew), an
editor (\$VISUAL, \$EDITOR, else vi), lp (printing). See README.md.
EOT
tar czf "dist/$D.tar.gz" -C "$T" "$D"
rm -rf "$T"
(cd dist && shasum -a 256 "$D.tar.gz" > "$D.tar.gz.sha256")
echo "built dist/$D.tar.gz"
