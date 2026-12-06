%global debug_package %{nil}
# SUSE's generator assumes every u record also creates a same-name group.
# The link account instead uses the core package's existing control group.
%global __provides_exclude ^group[(]liner_notes_link[)]$

Name:           liner-notes
Version:        0.77
Release:        2.suse
Summary:        Liner Notes multi-user bulletin board system
License:        GPL-3.0-only
URL:            https://github.com/matsuotakeshi/liner-notes
Source0:        %{name}-%{version}.tar.gz
ExclusiveArch:  i586
BuildRequires:  gcc
BuildRequires:  make
BuildRequires:  libopenssl-devel
BuildRequires:  sqlite3-devel
BuildRequires:  libssh-devel
BuildRequires:  python3 >= 3.11
BuildRequires:  systemd-rpm-macros
BuildRequires:  sysuser-tools
Requires:       python3 >= 3.11
Requires(pre):  shadow
%sysusers_requires

%description
Bulletin board with terminal and SSH access, message and file boards, private
mail, chat, and Door games. Service activation is managed by the administrator.

%package web
Summary:        Liner Notes Web connector
License:        GPL-3.0-only AND MIT
BuildArch:      noarch
Requires:       %{name} = %{version}-%{release}
Requires:       python3dist(aiohttp) >= 3.11
%sysusers_requires

%description web
Optional browser interface under a separate system account.

%package link
Summary:        Liner Notes signed board connector
BuildArch:      noarch
Requires:       %{name} = %{version}-%{release}
Requires:       python3dist(cryptography) >= 43
Requires(pre):  group(liner_notes_linkctl)
%sysusers_requires

%description link
Optional shared-board connector with mutual TLS and signed synchronization.

%package apparmor
Summary:        Liner Notes optional AppArmor profiles
BuildArch:      noarch
Requires:       %{name} = %{version}-%{release}
Requires:       apparmor-parser >= 4.0

%description apparmor
Named AppArmor profiles and opt-in systemd examples. Installation leaves
existing profile activation and service state to the administrator.

%prep
%setup -q

%build
%sysusers_generate_pre linux/rpm/sysusers/liner-notes.conf liner-notes liner-notes.conf
%sysusers_generate_pre linux/rpm/sysusers/liner-notes-web.conf liner-notes-web liner-notes-web.conf
%sysusers_generate_pre linux/rpm/sysusers/liner-notes-link.conf liner-notes-link liner-notes-link.conf
%make_build CC=gcc CPPFLAGS='-D_FILE_OFFSET_BITS=64 -D_TIME_BITS=64' CFLAGS='%{optflags}' SSH_CFLAGS=-DLINER_SSH SSH_LIBS=-lssh SQLITE_CFLAGS= SQLITE_LIBS=-lsqlite3

%install
/usr/bin/python3 scripts/install-linux.py --destdir %{buildroot} --prefix %{_prefix} --python /usr/bin/python3 --unitdir %{_unitdir}
/usr/bin/python3 linux/rpm/optional.py %{buildroot} /usr/bin/python3
for part in core web link; do
    /usr/bin/python3 linux/rpm/manifest.py %{buildroot} "$part" > "rpm-$part.list"
done
install -Dm0644 -t %{buildroot}%{_sysusersdir} linux/rpm/sysusers/*.conf
install -d -m 0700 %{buildroot}/var/lib/liner-notes %{buildroot}/var/log/liner-notes
install -Dm0644 -t %{buildroot}%{_sysconfdir}/apparmor.d linux/apparmor/profiles/*
install -Dm0644 -t %{buildroot}%{_sysconfdir}/apparmor.d/abstractions linux/apparmor/abstractions/*
install -Dm0644 -t %{buildroot}%{_datadir}/liner-notes-apparmor/systemd linux/apparmor/systemd/*
install -Dm0644 -t %{buildroot}%{_datadir}/liner-notes-apparmor/examples linux/apparmor/examples/*

%check
%make_build CC=gcc CPPFLAGS='-D_FILE_OFFSET_BITS=64 -D_TIME_BITS=64' CFLAGS='%{optflags}' SQLITE_CFLAGS= SQLITE_LIBS=-lsqlite3 test-chat
./test-chat

%pre -f liner-notes.pre
%pre web -f liner-notes-web.pre
%pre link -f liner-notes-link.pre

%post link
if [ ! -e /var/lib/liner-notes-link ] && [ ! -L /var/lib/liner-notes-link ]; then
    install -d -m 0700 -o liner_notes_link -g liner_notes_linkctl /var/lib/liner-notes-link || exit 1
fi
if [ -d /run/systemd/system ]; then systemctl daemon-reload >/dev/null 2>&1 || :; fi

%post
if [ -d /run/systemd/system ]; then systemctl daemon-reload >/dev/null 2>&1 || :; fi

%post web
if [ -d /run/systemd/system ]; then systemctl daemon-reload >/dev/null 2>&1 || :; fi

%preun
%service_del_preun liner-notes.service
%postun
%service_del_postun_without_restart liner-notes.service

%preun web
%service_del_preun liner-notes-web.service
%postun web
%service_del_postun_without_restart liner-notes-web.service

%preun link
%service_del_preun liner-notes-link.service
%postun link
%service_del_postun_without_restart liner-notes-link.service

%files -f rpm-core.list
%{_sysusersdir}/liner-notes.conf
%attr(0700,liner_notes,liner_notes) %dir /var/lib/liner-notes
%attr(0700,liner_notes,liner_notes) %dir /var/log/liner-notes

%files web -f rpm-web.list
%{_sysusersdir}/liner-notes-web.conf
%files link -f rpm-link.list
%{_sysusersdir}/liner-notes-link.conf

%files apparmor
%config(noreplace) %{_sysconfdir}/apparmor.d/liner-notes
%config(noreplace) %{_sysconfdir}/apparmor.d/liner-notes-*
%config(noreplace) %{_sysconfdir}/apparmor.d/abstractions/liner-notes-*
%{_datadir}/liner-notes-apparmor
