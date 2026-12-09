Name:           mcm
Version:        0.996
Release:        1%{?dist}
Summary:        Mail Commander: console mail client with calendar, PGP and themes

License:        GPL-3.0-or-later
URL:            https://github.com/Luke1970/mcm
Source0:        %{url}/archive/v%{version}/%{name}-%{version}.tar.gz

BuildRequires:  gcc
BuildRequires:  make
BuildRequires:  gawk
BuildRequires:  pkgconfig
BuildRequires:  pkgconfig(ncursesw)
BuildRequires:  pkgconfig(openssl)

Suggests:       gnupg2
Suggests:       xdg-utils
Suggests:       w3m

%description
Mail Commander (mcm) is a mail client for the console, written in C with
ncurses. It reads mail over IMAPS and POP3S and from local Maildir, mbox and
MH folders, shows plain text, HTML and Markdown mail, supports PGP through
gpg, color themes, and a CalDAV / iCalendar calendar that also shows
invitations from mail. Passwords can be stored encrypted with a master
password.

%prep
%autosetup

%build
%set_build_flags
%make_build PREFIX=%{_prefix}

%install
%make_install PREFIX=%{_prefix}

%check
make test PREFIX=%{_prefix}

%files
%license LICENSE
%doc README.md
%{_bindir}/mcm
%{_datadir}/mcm/

%changelog
* Wed Dec 09 2026 Luke1970 <95169692+Luke1970@users.noreply.github.com> - 0.996-1
- First package
