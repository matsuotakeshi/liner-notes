#!/usr/bin/env bash
# Disposable Rocky Linux 10 RPM revision upgrade; never run on a real host.
# No systemd is active. This does not prove running-service upgrade safety.
set -euo pipefail

if [[ "${CI_DISPOSABLE_ROCKY:-}" != 1 || ! -f /.dockerenv ||
      "$PWD" != /build/liner-notes || "$(id -u)" != 0 ]]; then
  echo 'Refusing to run outside the dedicated disposable Rocky CI container' >&2
  exit 2
fi
# shellcheck disable=SC1091
. /etc/os-release
if [[ "$ID" != rocky || "$VERSION_ID" != 10* || -d /run/systemd/system ]]; then
  echo 'Expected Rocky Linux 10 disposable container without running systemd' >&2
  exit 2
fi

packages=(liner-notes liner-notes-web liner-notes-link)
version=$(awk '$1 == "Version:" {print $2}' linux/rpm/liner-notes.spec)
test -n "$version"
dnf install -y --setopt=install_weak_deps=False epel-release
dnf install -y --setopt=install_weak_deps=False \
  /out/liner-notes-"$version"-1*.x86_64.rpm \
  /out/liner-notes-web-"$version"-1*.x86_64.rpm \
  /out/liner-notes-link-"$version"-1*.x86_64.rpm
for package in "${packages[@]}"; do
  actual=$(rpm -q --qf '%{VERSION}-%{RELEASE}' "$package")
  case "$actual" in "$version-1"|"$version-1".*) ;; *) exit 1 ;; esac
done
/usr/bin/liner-notes-doctor --check-doors --lang en --json > /tmp/liner-notes-doctor.json
python3 -c 'import json; r=json.load(open("/tmp/liner-notes-doctor.json")); assert r["read_only"] and r["exit_code"] == 0'

# The RPM %config(noreplace) entries must preserve local modifications.
config_hashes=/tmp/liner-notes-rpm-config-hashes
: > "$config_hashes"
for file in \
    /etc/liner-notes/liner-notes.env \
    /etc/liner-notes/web/web.toml \
    /etc/liner-notes/link.toml \
    /usr/share/liner-notes/banner.txt; do
  test -f "$file"
  printf '\n# CI-only customization marker\n' >> "$file"
  sha256sum "$file" >> "$config_hashes"
done

python3 -B ci/check_display_payload.py
display=/usr/share/liner-notes/display
display_local=/etc/liner-notes/display-local
default_menu="$display/ui/rtbbs/en/menus/main.txt"
local_menu="$display_local/ui/rtbbs/en/menus/main.txt"
default_prompt="$display/ui/rtbbs/en/menus/password-prompt.txt"
local_prompt="$display_local/ui/rtbbs/en/menus/password-prompt.txt"
install -d "$(dirname "$local_menu")"
printf 'Local station menu\n' > "$local_menu"
printf 'Local password prompt> ' > "$local_prompt"
sha256sum "$local_menu" "$local_prompt" >> "$config_hashes"
sha256sum "$default_menu" "$default_prompt" > /tmp/liner-notes-display-default.sha256
runuser -u liner_notes -- python3 -B tests/test_installed_display.py /usr/sbin/liner-notes "$display" "$display_local"
for file in "$default_menu" "$default_prompt"; do
  printf '\nPrevious package display marker\n' >> "$file"
done
test "$(stat -c '%U:%G %a' /var/lib/liner-notes-link)" = 'liner_notes_link:liner_notes_linkctl 700'
manual_unit=/etc/systemd/system/liner-notes-link.service
mkdir -p /etc/systemd/system
printf '# Local service override retained by package upgrades\n' > "$manual_unit"
sha256sum "$manual_unit" >> "$config_hashes"
# Simulate an existing manual account without rewriting its state ownership.
useradd --system --no-create-home --shell /sbin/nologin liner_link
chown liner_link /var/lib/liner-notes-link
state_metadata=$(stat -c '%u:%g %a' /var/lib/liner-notes-link)

# Synthetic test data and key only. No production keys are used.
mkdir -p /var/lib/liner-notes /var/lib/liner-notes-link
printf 'keep\n' > /var/lib/liner-notes/package-removal-test
printf 'CI-ONLY-SYNTHETIC-LINK-KEY\n' > /var/lib/liner-notes-link/ci-link-key
chmod 0600 /var/lib/liner-notes-link/ci-link-key
sha256sum /var/lib/liner-notes-link/ci-link-key >> "$config_hashes"
python3 - <<'PY'
import sqlite3
with sqlite3.connect("/var/lib/liner-notes/ci-package-upgrade.sqlite") as db:
    db.execute("CREATE TABLE ci_marker (value TEXT NOT NULL)")
    db.execute("INSERT INTO ci_marker VALUES ('kept-across-rpm-upgrade')")
PY

# Only in this throwaway filesystem: bump RPM release, not app version.
python3 - <<'PY'
from pathlib import Path
path = Path("linux/rpm/liner-notes.spec")
old = "Release:        1%{?dist}"
text = path.read_text(encoding="utf-8")
if text.count(old) != 1:
    raise SystemExit("Unexpected RPM release definition")
path.write_text(text.replace(old, "Release:        2%{?dist}"), encoding="utf-8")
PY
python3 scripts/build-rpm.py /build/rpm-upgrade-work

# Test the three packages as one version-coupled dependency set.
upgrade_packages=()
while IFS= read -r -d '' filename; do
  name="$(rpm -qp --qf '%{NAME}' "$filename")"
  case "$name" in
    liner-notes|liner-notes-web|liner-notes-link)
      upgrade_packages+=("$filename")
      ;;
  esac
done < <(find /build/rpm-upgrade-work/RPMS -type f -name '*.rpm' -print0)
test "${#upgrade_packages[@]}" -eq 3
python3 ci/test-deploy-package-adapter.py rocky10 "${upgrade_packages[@]}"
# Only the isolated prior-release rehearsal receives the test revision.
if [[ -d /upgrade-only ]]; then
  cp "${upgrade_packages[@]}" /upgrade-only/
fi

for package in "${packages[@]}"; do
  actual=$(rpm -q --qf '%{VERSION}-%{RELEASE}' "$package")
  case "$actual" in "$version-2"|"$version-2".*) ;; *) exit 1 ;; esac
done
check_retained() {
sha256sum -c "$config_hashes"
sha256sum -c /tmp/liner-notes-display-default.sha256
runuser -u liner_notes -- /usr/sbin/liner-notes --check-display-resources \
  --display-dir "$display" --display-local-dir "$display_local" --lang en
test "$(stat -c '%u:%g %a' /var/lib/liner-notes-link)" = "$state_metadata"
test "$(cat /var/lib/liner-notes/package-removal-test)" = keep
python3 - <<'PY'
import sqlite3
with sqlite3.connect("/var/lib/liner-notes/ci-package-upgrade.sqlite") as db:
    assert db.execute("PRAGMA integrity_check").fetchone() == ("ok",)
    assert db.execute("SELECT value FROM ci_marker").fetchone() == ("kept-across-rpm-upgrade",)
PY
python3 -B ci/check_display_payload.py
runuser -u liner_notes -- python3 -B tests/test_installed_display.py /usr/sbin/liner-notes "$display" "$display_local"
}
check_retained
python3 ci/test-deploy-package-adapter.py rocky10 --restore-revision \
  /out/liner-notes-"$version"-1*.x86_64.rpm /out/liner-notes-{web,link}-"$version"-1*.x86_64.rpm
for package in "${packages[@]}"; do
  actual=$(rpm -q --qf '%{VERSION}-%{RELEASE}' "$package")
  case "$actual" in "$version-1"|"$version-1".*) ;; *) exit 1 ;; esac
done
check_retained
echo "PASS: same-source packaging revision rollback to $version-1 with installed data and local display overrides retained"

dnf remove -y --setopt=install_weak_deps=False "${packages[@]}"
test "$(cat /var/lib/liner-notes/package-removal-test)" = keep
test -s /var/lib/liner-notes-link/ci-link-key
test -f "$manual_unit"
test -f "$local_menu" && test -f "$local_prompt"
python3 -B ci/check_display_payload.py --removed
test ! -e "$default_menu" && test ! -e "$default_prompt"
test -s /var/lib/liner-notes/ci-package-upgrade.sqlite
echo "PASS: disposable Rocky 10 RPM $version-1 -> $version-2, modified configs, SQLite and synthetic link-key preserved"
