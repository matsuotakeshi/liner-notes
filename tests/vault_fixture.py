"""Common setup and wire helpers for the vault integration tests."""

import subprocess

from test_notes import page


def vault_cli(ctl, *, timeout):
    def cli(*args, ok=True, preexec_fn=None):
        r = subprocess.run(
            [ctl, *map(str, args)],
            capture_output=True,
            text=True,
            encoding='utf-8',
            timeout=timeout,
            preexec_fn=preexec_fn,
        )
        assert (r.returncode == 0) == ok, (args, r.stdout, r.stderr)
        return r.stdout

    return cli


def stage_legacy_index(root, vaultctl, vault, payload, *, name, description):
    """Populate a vault and stage its legacy index for the structured database importer."""
    subprocess.run([vaultctl, "init", vault], check=True, capture_output=True)
    subprocess.run(
        [vaultctl, "import", vault, payload, name, description], check=True, capture_output=True
    )
    legacy = root / "legacy"
    (legacy / "vault").mkdir(parents=True)
    (vault / "index.dat").rename(legacy / "vault" / "index.dat")
    return legacy


def read_audit_events(admin):
    events = []
    cursor = 0
    while True:
        _, rows, cursor = page(admin, 'FILEAUDIT' + (f' {cursor}' if cursor else ''))
        events += rows
        if not cursor:
            break
    return events
