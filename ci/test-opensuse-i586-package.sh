#!/usr/bin/env bash
# Real RPM transactions in the official disposable openSUSE i586 image.
set -euo pipefail
if [[ ! -f /.dockerenv || "$(id -u)" != 0 || -d /run/systemd/system ||
      "${LINER_DISPOSABLE_X86_SUSE:-}" != 1 || ! -d /candidates || ! -d /fixture || ! -d /evidence ]]; then
    echo 'Expected a disposable openSUSE i586 package test container' >&2
    exit 2
fi
. /etc/os-release
test "$ID" = opensuse-tumbleweed
test "$(getconf LONG_BIT)" = 32
zypper --non-interactive refresh
zypper --non-interactive install --no-recommends python3
cd /source
python3 scripts/release_manifest.py verify --platform opensuse-tumbleweed-i586 \
    --source-sha "$SOURCE_SHA" --manifest /candidates/RELEASE-MANIFEST.json
(cd /candidates && sha256sum -c SHA256SUMS)
packages=(liner-notes liner-notes-web liner-notes-link liner-notes-apparmor)
files=(/candidates/liner-notes-*.rpm)
test "${#files[@]}" -eq "${#packages[@]}"
# Only these local, verified candidate RPMs are unsigned. Repository verification stays enabled.
zypper --non-interactive install --no-recommends --allow-unsigned-rpm "${files[@]}"
rpm -q "${packages[@]}"
python3 -B ci/test_x86_installed_link.py opensuse-i586
config=/etc/liner-notes/liner-notes.env
data=/var/lib/liner-notes/x86-transaction-test
printf '\n# synthetic package test\n' >> "$config"
printf 'synthetic persistent game and board marker\n' > "$data"
sha256sum "$config" > /tmp/x86-config.sha256
sha256sum "$data" > /tmp/x86-data.sha256
zypper --non-interactive install --force --no-recommends --allow-unsigned-rpm "${files[@]}"
sha256sum -c /tmp/x86-config.sha256 /tmp/x86-data.sha256
zypper --non-interactive remove "${packages[@]}"
for name in "${packages[@]}"; do
    if rpm -q "$name"; then exit 1; fi
done
sha256sum -c /tmp/x86-data.sha256
zypper --non-interactive install --no-recommends --allow-unsigned-rpm "${files[@]}"
rpm -q "${packages[@]}"
sha256sum -c /tmp/x86-data.sha256
if ! sha256sum --status -c /tmp/x86-config.sha256; then
    test "$(sha256sum "$config.rpmsave" | cut -d' ' -f1)" = "$(cut -d' ' -f1 /tmp/x86-config.sha256)"
fi
printf '%s\n' 'PASS openSUSE i586: zypper install, reinstall, remove, add and config/data retention'
