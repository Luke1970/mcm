Packaging mcm
=============

Packages of Mail Commander (mcm) for Linux distributions. Everything here
starts from the static Linux program (make static, see README.md), except
rpm/mcm.spec, which builds mcm from the source.

  aur/mail-commander-bin/   PKGBUILD and .SRCINFO for the AUR (Arch, Manjaro)
  nfpm/nfpm.yaml            .deb, .rpm and .apk of the static program (nfpm)
  rpm/mcm.spec              RPM built from the source (Fedora, openSUSE,
                            COPR, OBS)


Ready-made packages
-------------------

https://sc00by.nl/software/mcm/bin/ has one file per distribution family,
each with a .sha256 next to it:

  mcm_0.996-1_amd64.deb                          Debian, Ubuntu, Mint
  mcm-0.996-1.x86_64.rpm                         Fedora, CentOS/RHEL/Rocky/Alma,
                                                 openSUSE
  mcm_0.996-r1_x86_64.apk                        Alpine
  mail-commander-bin-0.996-1-x86_64.pkg.tar.zst  Arch, Manjaro

They hold the static program, so they work on every version of a
distribution (no libraries needed). Files:

  /usr/lib/mcm/mcm            the program
  /usr/lib/mcm/themes         link to /usr/share/mcm/themes (mcm finds its
                              themes next to the program)
  /usr/bin/mcm                link to /usr/lib/mcm/mcm
  /usr/share/mcm/themes/      the 9 themes
  /usr/share/doc/mcm/README.md, /usr/share/licenses/mcm/LICENSE

The Arch package uses /usr/lib/mail-commander and /usr/share/mail-commander
instead (the AUR name mcm is taken by a file compressor).


Installing (one line each)
--------------------------

Debian / Ubuntu:
  curl -LO https://sc00by.nl/software/mcm/bin/mcm_0.996-1_amd64.deb && sudo apt install ./mcm_0.996-1_amd64.deb

Arch / Manjaro:
  curl -LO https://sc00by.nl/software/mcm/bin/mail-commander-bin-0.996-1-x86_64.pkg.tar.zst && sudo pacman -U mail-commander-bin-0.996-1-x86_64.pkg.tar.zst

Fedora, CentOS / RHEL / Rocky / Alma:
  sudo dnf install https://sc00by.nl/software/mcm/bin/mcm-0.996-1.x86_64.rpm

openSUSE:
  sudo zypper install --allow-unsigned-rpm https://sc00by.nl/software/mcm/bin/mcm-0.996-1.x86_64.rpm

Alpine:
  wget https://sc00by.nl/software/mcm/bin/mcm_0.996-r1_x86_64.apk && sudo apk add --allow-untrusted mcm_0.996-r1_x86_64.apk

Why not all directly from the address: apt cannot install from a URL;
pacman and apk can, but then require a signature (these packages are not
signed), which they do not ask for a local file. zypper asks about unsigned
packages unless --allow-unsigned-rpm is given.

Removing: apt remove mcm, dnf remove mcm, zypper remove mcm, apk del mcm,
pacman -R mail-commander-bin.

Tested on (in containers, install + mcm --version + themes + remove,
2026-12-09): Debian stable and oldstable, Ubuntu 24.04 and 20.04, Fedora 45
and 41, CentOS Stream 9, Rocky Linux 8, openSUSE Tumbleweed and Leap 15.6,
Alpine latest and 3.18, Arch.


Building the packages
---------------------

.deb, .rpm, .apk (nfpm, in a container):

  make static
  mkdir /tmp/pkg && cd /tmp/pkg
  tar xzf ~/programming/C/mcm/dist/mcm-0.996-linux-x86_64.tar.gz
  cp ~/programming/C/mcm/packaging/nfpm/nfpm.yaml .
  for f in deb rpm apk; do
      podman run --rm -v "$PWD":/w:Z -w /w docker.io/goreleaser/nfpm \
          package -f nfpm.yaml -p $f -t out/
  done

Arch (makepkg, in an Arch container or on Arch):

  cd packaging/aur/mail-commander-bin
  makepkg -f
  makepkg --printsrcinfo > .SRCINFO

  The PKGBUILD downloads the tarball from the GitHub release v$pkgver, so
  that release must have mcm-VERSION-linux-x86_64.tar.gz.

RPM from the source (rpmbuild; also for Fedora COPR or the openSUSE Build
Service):

  rpmbuild -ba packaging/rpm/mcm.spec      (tarball in ~/rpmbuild/SOURCES)

  On openSUSE add --define "_topdir $HOME/rpmbuild". The spec takes the
  source from the GitHub tag v$version: that tag must point to the code of
  that version. Tested on Fedora 45 and openSUSE Tumbleweed (make test runs
  in %check). rpmlint only reports spelling (ncurses, mbox, gpg, iCalendar)
  and the missing man page.

Then copy the files to sc00by.nl/software/mcm/bin/ with a .sha256 each:

  for f in *.deb *.rpm *.apk *.zst; do sha256sum "$f" > "$f.sha256"; done


A new version
-------------

  1. Set the version in nfpm/nfpm.yaml, rpm/mcm.spec (plus a %changelog
     entry) and aur/mail-commander-bin/PKGBUILD (pkgver, pkgrel=1).
  2. make static, put the tarball on the GitHub release (tag vVERSION).
  3. Build the packages as above; in the PKGBUILD the new sha256sums_x86_64
     (sha256sum of the tarball), then .SRCINFO again.
  4. Put the new files in sc00by.nl/software/mcm/bin/ and change the file
     names in the commands (here, README.md and the software page).
  5. Push PKGBUILD and .SRCINFO to the AUR.
