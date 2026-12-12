# Sourced by the two disposable x86 transaction tests only.
[[ -f /.dockerenv && $(id -u) == 0 && ! -d /run/systemd/system &&
   ( ${LINER_DISPOSABLE_X86_DEBIAN:-} == 1 || ${LINER_DISPOSABLE_X86_SUSE:-} == 1 ) ]] || exit 2
display=/usr/share/liner-notes/display
display_local=/etc/liner-notes/display-local
display_prompt="$display_local/ui/rtbbs/ja/menus/password-prompt.txt"
display_menu="$display_local/ui/mmm/en/menus/main.txt"
install -d "$(dirname "$display_prompt")" "$(dirname "$display_menu")"
printf '試験用パスワード> ' > "$display_prompt"
printf 'Local MMM station menu\n' > "$display_menu"
sha256sum "$display_prompt" "$display_menu" > /tmp/x86-display-local.sha256

check_display() {
    sha256sum -c /tmp/x86-display-local.sha256
    python3 -B /source/ci/check_display_payload.py "$@"
    if [[ $# == 0 ]]; then
        python3 - "$display" "$display_local" <<'PY'
import pwd, subprocess, sys
account = pwd.getpwnam('liner_notes')
if not account.pw_uid or not account.pw_gid:
    raise ValueError("Invalid service account")
for lang in ('ja', 'en'):
    subprocess.run(['/usr/sbin/liner-notes', '--check-display-resources', '--lang', lang,
                    '--display-dir', sys.argv[1], '--display-local-dir', sys.argv[2]],
                   user=account.pw_uid, group=account.pw_gid, extra_groups=[], check=True, timeout=60)
subprocess.run([sys.executable, '-B', '/source/tests/test_installed_display.py',
                '/usr/sbin/liner-notes', sys.argv[1], sys.argv[2], '--x86-fixture'],
               user=account.pw_uid, group=account.pw_gid, extra_groups=[], check=True, timeout=120)
PY
    fi
}
check_display
