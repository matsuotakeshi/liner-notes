"""Real resume checker can be rerun, and failed validation preserves its receipt."""

from pathlib import Path
import hashlib
import json
import subprocess
import sys
import tempfile

tool = Path(__file__).resolve().parents[1] / 'ports/test-resume.py'


def probe(receiver, sender, receipt):
    return subprocess.run(
        [sys.executable, tool, receiver, sender, '--receipt', receipt],
        capture_output=True,
        text=True,
        timeout=45,
    )


def check_success(receiver, sender, receipt, expected):
    result = probe(receiver, sender, receipt)
    assert result.returncode == 0, (result.stdout, result.stderr)
    value = json.loads(result.stdout)
    assert value['receipt_status'] == expected
    assert 0 < value['sender_wire_bytes'] < value['payload_bytes']
    print(json.dumps(value, sort_keys=True))


def run(receiver, sender):
    identity = dict(
        patch='crc32-lp64-v1', sha256=hashlib.sha256(Path(receiver).read_bytes()).hexdigest()
    )
    with tempfile.TemporaryDirectory(prefix='receipt71-') as tmp:
        receipt = Path(tmp) / 'resume.json'
        check_success(receiver, sender, receipt, 'created')
        before = receipt.read_bytes()
        assert json.loads(before) == identity, 'wrong receiver receipt'
        check_success(receiver, sender, receipt, 'unchanged')
        assert receipt.read_bytes() == before, 'receipt changed on reuse'

        # A usage error or a Python crash does not demonstrate a rejected transfer.
        result = probe(receiver, '/usr/bin/false', receipt)
        assert result.returncode == 1 and not result.stdout, 'unexpected checker result'
        assert result.stderr.strip(), 'missing failure diagnostic'
        assert 'Traceback (most recent call last)' not in result.stderr, 'checker crashed'
        assert receipt.read_bytes() == before, 'receipt changed on failure'
    print(
        'PASS real partial-file resume twice, duplicate receipt reuse, failed engine preserves validated receipt'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
