"""Idle watchdogs permit ongoing sends/receives and stop silent peers."""

import os
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from zmodem_connector import ZmodemProcess, TransferFailure
from legacy_transfer import Wire


def check_sender_timeout(directory, engine, stalled):
    read_fd, write_fd = os.pipe()
    output_fd, send_fd = os.pipe()
    data = bytearray()

    def drain():
        while chunk := os.read(output_fd, 4096):
            data.extend(chunk)

    worker = threading.Thread(target=drain)
    worker.start()
    start = time.monotonic()
    try:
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
    finally:
        for fd in (read_fd, write_fd, send_fd):
            os.close(fd)
        worker.join()
        os.close(output_fd)
    if not stalled:
        assert bytes(data) == b'x' * 9 and time.monotonic() - start > 1


def check_receiver_timeout():
    read_fd, write_fd = os.pipe()

    def produce():
        for _ in range(8):
            os.write(write_fd, b'y')
            time.sleep(0.2)

    worker = threading.Thread(target=produce)
    worker.start()
    wire = Wire(read_fd, write_fd, 1, lambda: None)
    assert wire.read(8) == b'y' * 8
    worker.join()
    try:
        wire.read(1)
        raise AssertionError('silent peer accepted')
    except TransferFailure as error:
        assert error.code == 'TIMEOUT'
    os.close(read_fd)
    os.close(write_fd)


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
