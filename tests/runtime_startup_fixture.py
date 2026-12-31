"""Short runtime invocations for tests that expect startup to be rejected."""

import subprocess


def probe_startup(binary, board, members, catalog=None, *, admins=None):
    """Leave the exit status, diagnostics and on-disk checks to each scenario."""
    command = [binary]
    if admins is not None:
        command.extend(['--admins', str(admins)])
    command.extend(['0', str(board), str(members)])
    if catalog is not None:
        command.append(str(catalog))
    return subprocess.run(command, capture_output=True, timeout=10)
