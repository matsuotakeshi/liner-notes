"""Exercise concurrent real ZMODEM peers with isolated synthetic batches."""

import argparse
from concurrent.futures import ProcessPoolExecutor
import hashlib
import json
import multiprocessing
import os
import platform
from pathlib import Path
import shutil
import tempfile
import time

from test_zmodem import peer
from zmodem_fixture import signal_failure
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
                hashlib.file_digest(source, "sha256").digest() != expected[path.name]
            ):
                raise ValueError("ZMODEM payload mismatch")


class _BatchClock:
    """Track a single worker's duration from the first synchronized receive."""

    def __init__(self, args, barrier, stop):
        self.barrier = barrier
        self.stop = stop
        self.allowance_ns = (args.seconds + args.grace) * 10**9
        self.opened_ns = None
        self.start_ns = None

    def start_once(self):
        if self.start_ns is None:
            # The sender is already running. Record readiness before waiting
            # but exclude that wait from both the duration and the first batch.
            self.opened_ns = time.monotonic_ns()
            self.barrier.wait(timeout=30)
            self.start_ns = time.monotonic_ns()

    def check(self):
        if self.stop.is_set():
            raise RuntimeError("another transfer failed")
        if self.start_ns is not None and time.monotonic_ns() > self.start_ns + self.allowance_ns:
            raise TimeoutError("ZMODEM run exceeded completion allowance")


def _verify_and_remove(received, expected, size):
    # Keep every file until the entire batch passes size and digest checks.
    verify(received, expected, size)
    for path in received:
        path.unlink()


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
    clock = _BatchClock(args, ready, failed)

    def receive(fd):
        clock.start_once()
        return engine.receive_many(dst, fd, fd, clock.check)

    batches = 0
    longest_ns = 0
    while True:
        began = time.monotonic_ns()
        clock.check()
        received = peer(args.sender, ["--", *expected], src, receive)
        _verify_and_remove(received, expected, args.size)
        clock.check()
        batches += 1
        end = time.monotonic_ns()
        longest_ns = max(longest_ns, end - max(clock.start_ns, began))
        elapsed_ns = end - clock.start_ns
        if elapsed_ns >= args.seconds * 10**9:
            return {
                "worker": slot,
                "batches": batches,
                "seconds": round(elapsed_ns / 1e9, 3),
                "opened_ns": clock.opened_ns,
                "end_ns": end,
                "longest_batch_ns": longest_ns,
                "verified_bytes": args.size * args.files * batches,
            }


def summarize(results, args):
    if sorted(r["worker"] for r in results) != list(range(args.parallel)):
        raise ValueError("missing or duplicate transfer worker")
    overlap = min(r["end_ns"] for r in results) - max(r["opened_ns"] for r in results)
    if overlap < args.seconds * 10**9:
        raise ValueError("insufficient common transfer interval")
    for r in results:
        if (
            r["batches"] < args.min_batches
            or r["verified_bytes"] != r["batches"] * args.files * args.size
        ):
            raise ValueError("incomplete transfer counts")
    batches = sum(r["batches"] for r in results)
    return {
        "overlap_ns": overlap,
        "batches": batches,
        "verified_files": batches * args.files,
        "verified_bytes": sum(r["verified_bytes"] for r in results),
    }


def worker(slot, root, args):
    with signal_failure(failed, ready):
        return exercise(slot, root, args)


def parse_options():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("receiver", type=Path)
    parser.add_argument("sender", type=Path)
    parser.add_argument("--parallel", type=int, default=2)
    parser.add_argument("--seconds", type=int, default=2)
    parser.add_argument("--grace", type=int, default=300, help="extra seconds for final batch")
    parser.add_argument("--min-batches", type=int, default=1)
    parser.add_argument("--files", type=int, default=2)
    parser.add_argument("--bytes", type=int, dest="size", default=65536)
    args = parser.parse_args()
    for name, value, limit in (
        ("parallel", args.parallel, 32),
        ("seconds", args.seconds, 86400),
        ("grace", args.grace, 3600),
        ("files", args.files, MAX_BATCH_FILES),
        ("bytes", args.size, MAX_BYTES),
    ):
        if not 1 <= value <= limit:
            parser.error(f"--{name} must be 1..{limit}")
    if args.min_batches < 1:
        parser.error("--min-batches must be positive")
    batch_size = args.files * args.size
    if batch_size > MAX_BATCH_BYTES:
        parser.error("batch exceeds configured byte limit")
    args.receiver = str(args.receiver.resolve(strict=True))
    args.sender = str(args.sender.resolve(strict=True))
    return parser, args, batch_size


def run_workers(parser, args, batch_size):
    ctx = multiprocessing.get_context("spawn")
    with tempfile.TemporaryDirectory(prefix="ln-zmodem-soak-") as scratch:
        if shutil.disk_usage(scratch).free < 2 * args.parallel * batch_size + 64 * 1024**2:
            parser.error("insufficient scratch space for concurrent senders and receivers")
        barrier, stop = ctx.Barrier(args.parallel), ctx.Event()
        with (
            ProcessPoolExecutor(
                args.parallel,
                mp_context=ctx,
                initializer=setup,
                initargs=(barrier, stop),
            ) as pool,
            signal_failure(stop, barrier),
        ):
            tasks = [
                pool.submit(worker, slot, Path(scratch), args) for slot in range(args.parallel)
            ]
            results = [task.result() for task in tasks]
    return results


def report_batches(args, results):
    print(
        json.dumps(
            {
                "test": "zmodem-soak",
                "result": "PASS",
                "parallel": args.parallel,
                "seconds": args.seconds,
                "grace": args.grace,
                "bytes_per_file": args.size,
                "files_per_batch": args.files,
                "digest": "sha256",
                "workers": results,
                "min_batches": args.min_batches,
                "system": platform.platform(),
                "source_sha": os.environ.get("GITHUB_SHA"),
                "run_id": os.environ.get("GITHUB_RUN_ID"),
                "run_attempt": os.environ.get("GITHUB_RUN_ATTEMPT"),
                "engine_sha256": {
                    key: hashlib.sha256(Path(path).read_bytes()).hexdigest()
                    for key, path in (("lrz", args.receiver), ("lsz", args.sender))
                },
                **summarize(results, args),
            }
        )
    )


def main():
    parser, args, batch_size = parse_options()
    results = run_workers(parser, args, batch_size)
    report_batches(args, results)


if __name__ == "__main__":
    main()
