"""Exercise concurrent real ZMODEM peers with isolated synthetic batches."""
import argparse
from concurrent.futures import ProcessPoolExecutor
import hashlib
import json
import multiprocessing
import os
from pathlib import Path
import shutil
import tempfile
import time

from test_zmodem import peer
from zmodem_connector import MAX_BATCH_BYTES, MAX_BATCH_FILES, MAX_BYTES, ZmodemProcess


def setup(barrier, stop):
    global ready, failed
    ready, failed = barrier, stop


def payload(path, size):
    block = os.urandom(min(size, 65536))
    digest = hashlib.sha256()
    with path.open("xb") as target:
        while size:
            chunk = block[:size]
            target.write(chunk)
            digest.update(chunk)
            size -= len(chunk)
    return digest.digest()


def verify(received, expected, size):
    if len(received) != len(expected) or {p.name for p in received} != expected.keys():
        raise ValueError("unexpected ZMODEM batch contents")
    for path in received:
        with path.open("rb") as source:
            if os.fstat(source.fileno()).st_size != size or (
                    hashlib.file_digest(source, "sha256").digest() != expected[path.name]):
                raise ValueError("ZMODEM payload mismatch")


def exercise(slot, root, args):
    # Workers are separate processes because the engine sets child limits before exec.
    src, dst = root / f"source-{slot}", root / f"received-{slot}"
    src.mkdir()
    dst.mkdir()
    engine = ZmodemProcess(args.receiver, args.sender, timeout=120)
    expected = {}
    for i in range(args.files):
        name = f"data-{slot}-{i}.bin"
        expected[name] = payload(src / name, args.size)
    batches = 0
    start = None

    def check():
        if failed.is_set():
            raise RuntimeError("another transfer failed")
        if start is not None and time.monotonic() > start + args.seconds + args.grace:
            raise TimeoutError("ZMODEM run exceeded completion allowance")

    def receive(fd):
        nonlocal start
        if start is None:
            # Every first sender has been started by peer() before releasing receivers.
            ready.wait(timeout=30)
            start = time.monotonic()
        return engine.receive_many(dst, fd, fd, check)

    while True:
        check()
        received = peer(args.sender, ["--", *expected], src, receive)
        verify(received, expected, args.size)
        for path in received:
            path.unlink()
        check()
        batches += 1
        elapsed = time.monotonic() - start
        if elapsed >= args.seconds:
            return {"worker": slot, "batches": batches, "seconds": round(elapsed, 3),
                    "verified_bytes": args.size * args.files * batches}


def worker(slot, root, args):
    try:
        return exercise(slot, root, args)
    except BaseException:
        failed.set()
        ready.abort()
        raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("receiver", type=Path)
    parser.add_argument("sender", type=Path)
    parser.add_argument("--parallel", type=int, default=2)
    parser.add_argument("--seconds", type=int, default=2)
    parser.add_argument("--grace", type=int, default=300, help="extra seconds for final batch")
    parser.add_argument("--files", type=int, default=2)
    parser.add_argument("--bytes", type=int, dest="size", default=65536)
    args = parser.parse_args()
    for name, value, limit in (("parallel", args.parallel, 32), ("seconds", args.seconds, 86400),
                               ("grace", args.grace, 3600), ("files", args.files, MAX_BATCH_FILES),
                               ("bytes", args.size, MAX_BYTES)):
        if not 1 <= value <= limit:
            parser.error(f"--{name} must be 1..{limit}")
    batch_size = args.files * args.size
    if batch_size > MAX_BATCH_BYTES:
        parser.error("batch exceeds configured byte limit")
    args.receiver = str(args.receiver.resolve(strict=True))
    args.sender = str(args.sender.resolve(strict=True))
    ctx = multiprocessing.get_context("spawn")
    with tempfile.TemporaryDirectory(prefix="ln-zmodem-soak-") as scratch:
        if shutil.disk_usage(scratch).free < 2 * args.parallel * batch_size + 64 * 1024 ** 2:
            parser.error("insufficient scratch space for concurrent senders and receivers")
        with ProcessPoolExecutor(args.parallel, mp_context=ctx, initializer=setup,
                                 initargs=(ctx.Barrier(args.parallel), ctx.Event())) as pool:
            tasks = [pool.submit(worker, slot, Path(scratch), args) for slot in range(args.parallel)]
            results = [task.result() for task in tasks]
    print(json.dumps({"test": "zmodem-soak", "result": "PASS", "parallel": args.parallel,
                      "seconds": args.seconds, "grace": args.grace, "bytes_per_file": args.size,
                      "files_per_batch": args.files, "digest": "sha256", "workers": results}))


if __name__ == "__main__":
    main()
