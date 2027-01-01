#!/usr/bin/env bash
# Never install these packages outside an isolated CI container.
set -euo pipefail
# Keep the three JSON receipts separate from all package/diagnostic output.
exec 3>&1 >&2
[[ ${CI_PREVIOUS_PACKAGE:-} == 1 && -f /.dockerenv && $PWD == /build/liner-notes &&
   $(id -u) == 0 && ! -d /run/systemd/system && ! -e /usr/sbin/liner-notes ]]
# shellcheck disable=SC1091
. /etc/os-release
target=$1
case "$target:$ID:$VERSION_ID" in
  debian13:debian:13)
    export CI_DISPOSABLE_DEBIAN=1 DEBIAN_FRONTEND=noninteractive
    old=(/out/*.deb)
    new=(/next/*.deb)
    apt-get --error-on=any update -qq
    apt-get install -y --no-install-recommends util-linux "${old[@]}"
    ;;
  rocky10:rocky:10|rocky10:rocky:10.*)
    export CI_DISPOSABLE_ROCKY=1
    python3 ci/rocky_mirrors.py
    old=(/out/*.rpm)
    new=(/next/*.rpm)
    dnf install -y --setopt=install_weak_deps=False epel-release
    dnf install -y --setopt=install_weak_deps=False util-linux "${old[@]}"
    ;;
  *) exit 2 ;;
esac

check_installed() {
  local path name expected actual
  for path in "$@"; do
    if [[ $target == debian13 ]]; then
      name=$(dpkg-deb -f "$path" Package)
      expected=$(dpkg-deb -f "$path" Version)
      actual=$(dpkg-query -W -f='${Version}' "$name")
      test "$(dpkg-query -W -f='${Status}' "$name")" = "install ok installed"
    else
      name=$(rpm -qp --qf '%{NAME}' "$path")
      expected=$(rpm -qp --qf '%{VERSION}-%{RELEASE}' "$path")
      actual=$(rpm -q --qf '%{VERSION}-%{RELEASE}' "$name")
    fi
    printf 'Installed %s %s, expected %s\n' "$name" "$actual" "$expected"
    test "$actual" = "$expected"
  done
}

check_installed "${old[@]}"
sha256sum /usr/sbin/liner-notes /usr/sbin/liner-notes-web /usr/bin/liner-notes-link \
  /usr/bin/liner-notes-admin /usr/bin/liner-notes-dbconvert > /tmp/baseline.sha256
# The previous service definitions must also return intact. These containers
# have no systemd manager, so this does not claim an active MAC profile.
unit_dir=/usr/lib/systemd/system
sha256sum "$unit_dir"/liner-notes{,-web,-link}.service \
  /usr/share/liner-notes/door-services/liner-notes-door-{broker,isolation}.service >> /tmp/baseline.sha256
display_local=/etc/liner-notes/display-local
menus=$display_local/ui/rtbbs/en/menus
install -d "$menus"
printf 'Local station menu\n' > "$menus/main.txt"
printf 'Local password prompt> ' > "$menus/password-prompt.txt"
sha256sum "$menus/"*.txt > /tmp/local.sha256
for path in /etc/liner-notes/{liner-notes.env,link.toml,web/web.toml}; do
  test -f "$path"
  printf '\n# Previous release station\n' >> "$path"
  sha256sum "$path" >> /tmp/local.sha256
done
install -d -m 0700 -o liner_notes -g liner_notes /var/lib/liner-notes/package-rehearsal
runuser -u liner_notes -- python3 -B tests/test_installed_upgrade.py seed >&3

python3 -B ci/test-deploy-package-adapter.py "$target" "${new[@]}"
check_installed "${new[@]}"
sha256sum -c /tmp/local.sha256
test "$(sha256sum /usr/sbin/liner-notes)" != "$(head -n 1 /tmp/baseline.sha256)"
python3 -B ci/check_display_payload.py
runuser -u liner_notes -- python3 -B tests/test_installed_display.py \
  /usr/sbin/liner-notes /usr/share/liner-notes/display "$display_local"
runuser -u liner_notes -- python3 -B tests/test_installed_upgrade.py upgrade >&3

python3 -B ci/test-deploy-package-adapter.py "$target" --restore-revision "${old[@]}"
check_installed "${old[@]}"
sha256sum -c /tmp/local.sha256 /tmp/baseline.sha256
python3 -B ci/check_display_payload.py --removed
runuser -u liner_notes -- python3 -B tests/test_installed_upgrade.py rollback >&3
