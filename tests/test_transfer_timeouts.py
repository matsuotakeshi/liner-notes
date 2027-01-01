"""Idle watchdogs permit ongoing sends/receives and stop silent peers."""

import os
import sys
import tempfile
import threading
import time
from contextlib import ExitStack, contextmanager
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from zmodem_connector import ZmodemProcess, TransferFailure
from legacy_transfer import Wire


@contextmanager
def _pipe():
    with ExitStack() as cleanup:
        read_fd, write_fd = os.pipe()
        cleanup.callback(os.close, write_fd)
        cleanup.callback(os.close, read_fd)
        yield read_fd, write_fd


@contextmanager
def _worker(action):
    errors = []

    def run():
        try:
            action()
        except BaseException as exc:
            errors.append(exc)

    worker = threading.Thread(target=run, daemon=True)
    worker.start()
    try:
        yield
    finally:
        worker.join(timeout=5)
        if worker.is_alive():
            raise TimeoutError('watchdog fixture worker did not stop')
        if errors:
            raise errors[0]


def check_sender_timeout(directory, engine, stalled):
    data = bytearray()

    def drain():
        while chunk := os.read(output_fd, 4096):
            data.extend(chunk)

    # Signal EOF before joining the drain, then release its read end.
    with ExitStack() as drained, ExitStack() as sending, _pipe() as (read_fd, write_fd):
        output_fd, send_fd = os.pipe()
        drained.callback(os.close, output_fd)
        sending.callback(os.close, send_fd)
        drained.enter_context(_worker(drain))
        start = time.monotonic()
        sender_process = ZmodemProcess(sender=str(engine), timeout=1)
        try:
            sender_process._run(
                str(engine),
                ['--stall'] if stalled else [],
                directory,
                read_fd,
                send_fd,
                lambda: None,
                False,
            )
        except TransferFailure as error:
            assert stalled and error.code == 'TIMEOUT', error
        else:
            assert not stalled
    if not stalled:
        assert bytes(data) == b'x' * 9 and time.monotonic() - start > 1


def check_receiver_timeout():
    def produce():
        for _ in range(8):
            os.write(write_fd, b'y')
            time.sleep(0.2)

    with _pipe() as (read_fd, write_fd):
        with _worker(produce):
            wire = Wire(read_fd, write_fd, 1, lambda: None)
            assert wire.read(8) == b'y' * 8
        try:
            wire.read(1)
            raise AssertionError('silent peer accepted')
        except TransferFailure as error:
            assert error.code == 'TIMEOUT'


def run():
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        engine = directory / 'engine'
        engine.write_text(
            '#!'
            + sys.executable
            + '\n'
            + '''
import sys,time,os
from pathlib import Path
if '--version' in sys.argv:print('lsz (GNU lrzsz) 0.13.1');raise SystemExit(0)
if '--stall' in sys.argv:time.sleep(3);raise SystemExit(0)
for i in range(9):os.write(1,b'x');time.sleep(.2)
Path(sys.argv[sys.argv.index('--journal')+1]).write_text('engine proto=z filename=file status=ok \\n')
'''
        )
        engine.chmod(0o700)
        # Actual child processes and OS pipes exercise the same relay as lrzsz.
        for stalled in (False, True):
            check_sender_timeout(directory, engine, stalled)
        check_receiver_timeout()
    print(
        'PASS common idle timeout: active process send and legacy receive exceed total timeout; stalled peers fail TIMEOUT'
    )


if __name__ == '__main__':
    run()
