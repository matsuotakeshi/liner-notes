"""Python PTY probes and process checks for the Telnet and SSH Door tests."""

import os
import sys
import time


def write_python_door(path, body):
    path.write_text('#!' + sys.executable + '\n' + body)
    path.chmod(0o700)


def assert_door_exited(pid, interval, reason):
    for _ in range(50):
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return
        time.sleep(interval)
    raise AssertionError(reason)
