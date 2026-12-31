"""Local worker assertions shared by the hosted native and package lease tests."""


def finish_worker(case, process, expected):
    try:
        process.wait(timeout=12)
        output = process.stdout.read().decode()
        case.assertEqual(process.returncode == 0, expected, output)
        return output
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
        process.stdout.close()
        try:
            process.stdin.close()
        except BrokenPipeError:
            pass
