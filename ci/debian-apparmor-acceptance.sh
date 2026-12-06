#!/bin/bash
# Called inside the Debian 13 VM lease by the trusted-main workflow.
set -euo pipefail
test "$(git rev-parse HEAD)" = "$GITHUB_SHA"
[[ "$GITHUB_SHA" =~ ^[0-9a-f]{40}$ ]]
ssh_args=(-i /home/ci/.ssh/id_ed25519_debian_ci -o IdentitiesOnly=yes -o BatchMode=yes
  -o PasswordAuthentication=no -o StrictHostKeyChecking=yes -o ConnectTimeout=10
  -o ServerAliveInterval=10 -o ServerAliveCountMax=3 ci-test@10.0.0.59)
mkdir -p apparmor-evidence
ssh "${ssh_args[@]}" 'cat /etc/os-release; uname -r
  for item in /sys/kernel/security/lsm /sys/module/apparmor/parameters/enabled; do
    if test -r "$item"; then cat "$item"; else printf "Unreadable: %s\n" "$item"; fi
  done
  if test -r /etc/ssh/ssh_host_ed25519_key.pub; then
    ssh-keygen -E sha256 -lf /etc/ssh/ssh_host_ed25519_key.pub
  fi
  if test -x /usr/sbin/apparmor_parser; then /usr/sbin/apparmor_parser --version; fi' |
  tee apparmor-evidence/inventory.txt
if [[ "$RUN_ENFORCE" = true ]]; then
  read -r expect _ < <(sha256sum ci/apparmor_root.py)
  actual=$(ssh "${ssh_args[@]}" 'sha256sum /usr/local/libexec/liner-notes-apparmor-ci')
  test "${actual%% *}" = "$expect"
  ssh "${ssh_args[@]}" "sudo -n /usr/local/libexec/liner-notes-apparmor-ci '$GITHUB_SHA'" |
    tee apparmor-evidence/enforce.json
  python3 -c 'import json,os; r=json.load(open("apparmor-evidence/enforce.json")); assert r["source_sha"]==os.environ["GITHUB_SHA"] and r["apparmor_file_boundaries_verified"] is True'
else
  echo 'Inventory only. Enforce acceptance was not run.' >> "$GITHUB_STEP_SUMMARY"
fi
