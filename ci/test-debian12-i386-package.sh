#!/usr/bin/env bash
# Package transaction test in a disposable Debian i386 container.
set -euo pipefail
if [[ ! -f /.dockerenv || "$(id -u)" != 0 || -d /run/systemd/system ||
      "${LINER_DISPOSABLE_X86_DEBIAN:-}" != 1 || ! -d /candidates || ! -d /source ]]; then
    echo 'Expected an isolated Debian i386 package test container' >&2
    exit 2
fi
. /etc/os-release
test "$ID:$VERSION_ID:$(dpkg --print-architecture)" = debian:12:i386
export DEBIAN_FRONTEND=noninteractive
apt-get --error-on=any update
apt-get install -y --no-install-recommends \
    build-essential debhelper clang python3 libssl-dev libsqlite3-dev libssh-dev apparmor
mkdir -p /build/liner-notes
cp -a /source/. /build/liner-notes/
cd /build/liner-notes
python3 scripts/release_manifest.py verify --platform debian12-i386 \
    --source-sha "$SOURCE_SHA" --manifest /candidates/RELEASE-MANIFEST.json
(cd /candidates && sha256sum -c SHA256SUMS)

version=$(dpkg-deb -f /candidates/liner-notes_*~deb12_i386.deb Version)
packages=(liner-notes liner-notes-web liner-notes-link)
names=(/candidates/liner-notes_*~deb12_i386.deb /candidates/liner-notes-{web,link}_*~deb12_all.deb)
policy=(/candidates/liner-notes-apparmor_*~deb12_all.deb)
test "${#names[@]}" = 3
test "${#policy[@]}" = 1
# Bookworm's standard parser cannot load the namespaced PTY hand-off flag.
# Verify the package declares and enforces that restriction before any service can use it.
dpkg-deb -f "${policy[0]}" Depends | grep -F 'apparmor (>= 4.0)'
parser_version=$(dpkg-query -W -f='${Version}' apparmor)
dpkg --compare-versions "$parser_version" lt 4.0
apt-get install -y "${names[@]}"
for package in "${packages[@]}"; do
    test "$(dpkg-query -W -f='${Version}' "$package")" = "$version"
done
python3 -c 'import aiohttp, cryptography; print(aiohttp.__version__, cryptography.__version__)'
. /source/ci/x86_display_fixture.sh
python3 -B /source/ci/test_x86_installed_link.py debian12-i386
if apt-get --simulate install "${policy[0]}" > /tmp/x86-apparmor-apt.log 2>&1; then
    echo 'Bookworm unexpectedly accepted an incompatible AppArmor policy package' >&2
    exit 1
fi
cat /tmp/x86-apparmor-apt.log
grep -F 'apparmor (>= 4.0)' /tmp/x86-apparmor-apt.log
python3 tests/test_x86_database.py update /usr/sbin/liner-notes \
    --input /fixture/x86-amd64-backup.tar.gz --output /tmp/installed-x86-backup.tar.gz

mkdir -p /var/lib/liner-notes /var/lib/liner-notes-link /etc/apparmor.d/local
cp /tmp/installed-x86-backup.tar.gz /var/lib/liner-notes/ci-backup.tar.gz
printf 'synthetic ssh key\n' > /var/lib/liner-notes/ci-host-key
printf 'synthetic link key\n' > /var/lib/liner-notes-link/ci-link-key
chmod 0600 /var/lib/liner-notes/ci-host-key /var/lib/liner-notes-link/ci-link-key
for config in /etc/liner-notes/liner-notes.env /etc/liner-notes/web/web.toml /etc/liner-notes/link.toml /etc/apparmor.d/local/liner-notes; do
    printf '\n# CI-only local setting\n' >> "$config"
done
sha256sum /etc/liner-notes/{liner-notes.env,web/web.toml,link.toml} /etc/apparmor.d/local/liner-notes > /tmp/x86-configs
sha256sum /var/lib/liner-notes/{ci-backup.tar.gz,ci-host-key} /var/lib/liner-notes-link/ci-link-key > /tmp/x86-data

apt-get install -y --reinstall -o Dpkg::Options::=--force-confold "${names[@]}"
check_display
sha256sum -c /tmp/x86-configs /tmp/x86-data

# Use a second packaging revision from this source, as in the existing Debian 13 test.
next="$version+ci1"
sed -i "1s/(.*)/($next)/" debian/changelog
LINER_DEBIAN12_I386=1 dpkg-buildpackage -b -us -uc
apt-get install -y -o Dpkg::Options::=--force-confold \
    "/build/liner-notes_${next}_i386.deb" "/build/liner-notes-web_${next}_all.deb" \
    "/build/liner-notes-link_${next}_all.deb"
for package in "${packages[@]}"; do test "$(dpkg-query -W -f='${Version}' "$package")" = "$next"; done
check_display
sha256sum -c /tmp/x86-configs /tmp/x86-data

apt-get remove -y "${packages[@]}"
check_display --removed
sha256sum -c /tmp/x86-configs /tmp/x86-data
apt-get install -y "${names[@]}"
check_display
sha256sum -c /tmp/x86-configs /tmp/x86-data
apt-get purge -y "${packages[@]}"
check_display --removed
sha256sum -c /tmp/x86-data
test -f /etc/apparmor.d/local/liner-notes
printf '%s\n' 'PASS Debian i386: apt install, AppArmor dependency rejection, runtime backup, reinstall, revision upgrade, remove, re-add and purge'
