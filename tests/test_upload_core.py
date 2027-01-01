import pathlib
import subprocess
import sys
import tempfile


def run(binary):
    with tempfile.TemporaryDirectory() as d:
        vault = pathlib.Path(d) / 'vault'
        command = [str(pathlib.Path(binary).resolve()), str(vault)]
        subprocess.run(command, check=True)
        index = vault / 'index.dat'
        before = index.read_bytes()
        # A separate process owns the lock. A failed open must not damage the journal.
        with index.open('r+b') as owner:
            if sys.platform == 'win32':
                import msvcrt

                msvcrt.locking(owner.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl

                fcntl.lockf(owner, fcntl.LOCK_EX | fcntl.LOCK_NB)
            subprocess.run([*command, '--busy'], check=True, timeout=15)
        subprocess.run([*command, '--reopen'], check=True, timeout=15)
        assert index.read_bytes() == before


if __name__ == '__main__':
    run(sys.argv[1])
