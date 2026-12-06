#!/usr/bin/env bash
# Real RPM transactions in the official disposable openSUSE i586 image.
set -euo pipefail
if [[ ! -f /.dockerenv || "$(id -u)" != 0 || -d /run/systemd/system ||
      "${LINER_DISPOSABLE_X86_SUSE:-}" != 1 || ! -d /candidates || ! -d /source ]]; then
    echo 'Expected a disposable openSUSE i586 package test container' >&2
    exit 2
fi
case "$#:${1:-}" in
    0:) mode=candidate; test -d /fixture; test -d /evidence ;;
    1:--hosted-rpm) mode=hosted ;;
    *) echo 'Unexpected test mode' >&2; exit 2 ;;
esac
. /etc/os-release
test "$ID" = opensuse-tumbleweed
test "$(getconf LONG_BIT)" = 32
zypper --non-interactive refresh
zypper --non-interactive install --no-recommends python3 diffutils
cd /source
if [[ $mode == candidate ]]; then
    python3 scripts/release_manifest.py verify --platform opensuse-tumbleweed-i586 \
        --source-sha "$SOURCE_SHA" --manifest /candidates/RELEASE-MANIFEST.json
    (cd /candidates && sha256sum -c SHA256SUMS)
fi
packages=(liner-notes liner-notes-web liner-notes-link liner-notes-apparmor)
files=(/candidates/liner-notes-*.rpm)
test "${#files[@]}" -eq "${#packages[@]}"
# Verify the generated RPM headers before a pre-existing account can mask a missing provider.
declare -A owners=(
    ['user(liner_notes)']=liner-notes ['group(liner_notes)']=liner-notes
    ['group(liner_notes_linkctl)']=liner-notes ['user(liner_notes_web)']=liner-notes-web
    ['group(liner_notes_web)']=liner-notes-web ['user(liner_notes_link)']=liner-notes-link
)
for capability in "${!owners[@]}"; do
    provider=${owners[$capability]}
    provider_files=(/candidates/"$provider"-[0-9]*.rpm)
    test "${#provider_files[@]}" = 1
    rpm -qp --provides "${provider_files[0]}" | awk '{print $1}' | grep -Fx "$capability"
done
for file in "${files[@]}"; do
    while read -r dependency; do
        [[ "$dependency" != 'group(liner_notes'* && "$dependency" != 'user(liner_notes'* ]] && continue
        test -n "${owners[$dependency]:-}" || { echo "Unprovided system identity: $dependency" >&2; exit 1; }
    done < <(rpm -qp --requires "$file" | awk '{print $1}')
done
# Only these local, verified candidate RPMs are unsigned. Repository verification stays enabled.
zypper --non-interactive install --no-recommends --allow-unsigned-rpm "${files[@]}"
rpm -q "${packages[@]}"
check_identities() {
    test "$(id -gn liner_notes)" = liner_notes
    test "$(id -gn liner_notes_web)" = liner_notes_web
    test "$(id -gn liner_notes_link)" = liner_notes_linkctl
    test "$(stat -c '%U:%G:%a' /var/lib/liner-notes)" = liner_notes:liner_notes:700
    test "$(stat -c '%U:%G:%a' /var/log/liner-notes)" = liner_notes:liner_notes:700
    test "$(stat -c '%U:%G:%a' /var/lib/liner-notes-link)" = liner_notes_link:liner_notes_linkctl:700
    test "$(stat -c '%U:%G:%a' /etc/liner-notes/liner-notes.env)" = root:liner_notes:640
    test "$(stat -c '%U:%G:%a' /etc/liner-notes/web/web.toml)" = root:liner_notes_web:640
    test "$(stat -c '%U:%G:%a' /etc/liner-notes/link.toml)" = root:liner_notes_linkctl:640
}
check_identities
getent passwd liner_notes liner_notes_web liner_notes_link > /tmp/x86-test-accounts
getent group liner_notes liner_notes_web liner_notes_linkctl > /tmp/x86-test-groups
if [[ $mode == candidate ]]; then
    python3 -B ci/test_x86_installed_link.py opensuse-i586
fi
verify_ids() {
    getent passwd liner_notes liner_notes_web liner_notes_link | diff - /tmp/x86-test-accounts
    getent group liner_notes liner_notes_web liner_notes_linkctl | diff - /tmp/x86-test-groups
}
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
verify_ids
zypper --non-interactive install --no-recommends --allow-unsigned-rpm "${files[@]}"
rpm -q "${packages[@]}"
sha256sum -c /tmp/x86-data.sha256
if ! sha256sum --status -c /tmp/x86-config.sha256; then
    test "$(sha256sum "$config.rpmsave" | cut -d' ' -f1)" = "$(cut -d' ' -f1 /tmp/x86-config.sha256)"
fi
check_identities
verify_ids
printf '%s\n' 'PASS openSUSE i586: zypper install, reinstall, remove, add and config/data retention'
