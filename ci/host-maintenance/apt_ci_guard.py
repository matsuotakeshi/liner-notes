#!/usr/bin/python3
"""Serialize cicd's unattended APT upgrades with job and guest admission."""

import json
from pathlib import Path
import re
import subprocess
import sys
import time


STATE = Path("/run/ci-apt-maintenance/state.json")
FLEET = Path("/var/lib/ci-vm-platform")
BROKER = "ci-vm-lease.service"
RUNNER = re.compile(r"actions\.runner\.[\w.@-]+\.service")


class Busy(RuntimeError):
    """There is work to preserve, so leave APT to its next scheduled run."""


def systemctl(*args):
    return subprocess.check_output(["/usr/bin/systemctl", *args], text=True, timeout=120)


def active_units():
    output = systemctl(
        "list-units",
        "--type=service",
        "--state=running",
        "--plain",
        "--no-legend",
        "actions.runner.*.service",
        BROKER,
    )
    units = [line.split()[0] for line in output.splitlines() if line.strip()]
    if BROKER not in units:
        raise Busy("the VM broker is unavailable")
    return [BROKER, *sorted(unit for unit in units if RUNNER.fullmatch(unit))]


def freezer_state(unit):
    return systemctl("show", "--property=FreezerState", "--value", unit).strip()


def active_guests():
    sys.path.insert(0, str(FLEET / "fleet-v1"))
    from pilot_smoke import Host

    result = Host()._request({"op": "inventory"}, timeout=15)["active_ci_vms"]
    if type(result) is not int or result < 0:
        raise ValueError("VM inventory returned an invalid count")
    return result


def require_idle():
    worker = subprocess.run(
        ["/usr/bin/pgrep", "-x", "Runner.Worker"], stdout=subprocess.DEVNULL, timeout=10
    )
    if worker.returncode == 0:
        raise Busy("a runner worker is active")
    if worker.returncode != 1:
        worker.check_returncode()
    claims = ("*.receipt", "*lease-held", "commission-*.json")
    if any(path for pattern in claims for path in FLEET.glob(pattern)):
        raise Busy("a VM lease or unresolved claim exists")
    connections = subprocess.check_output(
        ["/usr/bin/ss", "-xH", "state", "established"], text=True, timeout=10
    )
    if "/run/ci-vm-platform/" in connections:
        raise Busy("a VM broker client is connected")
    if active_guests() != 0:
        raise Busy("a managed CI guest is still running")


def dpkg_state():
    info = Path("/var/lib/dpkg/status").stat()
    return [info.st_ino, info.st_mtime_ns, info.st_size]


def wait_for_broker():
    sockets = [Path("/run/ci-vm-platform") / (name + ".sock") for name in ("job", "lease", "scope")]
    deadline = time.monotonic() + 20
    while not all(path.is_socket() for path in sockets):
        if time.monotonic() >= deadline:
            raise RuntimeError("VM broker sockets did not return after restart")
        time.sleep(0.2)


def save_state(state):
    pending = STATE.with_suffix(".tmp")
    pending.write_text(json.dumps(state), encoding="ascii")
    pending.replace(STATE)


def enter():
    if STATE.exists():
        raise RuntimeError("unfinished maintenance; run the cleanup first")
    require_idle()
    units = active_units()
    if any(freezer_state(unit) != "running" for unit in units):
        raise Busy("a CI unit is already frozen")
    state = {"units": units, "dpkg": dpkg_state(), "entered": False}
    save_state(state)
    systemctl("freeze", *units)
    if active_units() != units or any(freezer_state(unit) != "frozen" for unit in units):
        raise Busy("the CI unit set changed while being frozen")
    require_idle()
    state["entered"] = True
    save_state(state)
    print("CI is idle and frozen; unattended upgrade may start", flush=True)


def leave():
    if not STATE.exists():
        return
    state = json.loads(STATE.read_text(encoding="ascii"))
    units = state["units"]
    if not units or units[0] != BROKER or not all(RUNNER.fullmatch(unit) for unit in units[1:]):
        raise RuntimeError("invalid maintenance state")
    try:
        if state["entered"] and state["dpkg"] != dpkg_state():
            try:
                require_idle()
            except Busy as error:
                print(f"CI service restart deferred: {error}", flush=True)
                return
            # The update has finished. Bring the broker back before allowing
            # the runner listeners to admit jobs.
            systemctl("restart", BROKER)
            wait_for_broker()
            if units[1:]:
                systemctl("restart", *units[1:])
    finally:
        errors = []
        for unit in units:
            try:
                if freezer_state(unit) != "running":
                    systemctl("thaw", unit)
            except (OSError, subprocess.SubprocessError) as error:
                errors.append(f"{unit}: {error}")
        if errors:
            raise RuntimeError("CI thaw failed: " + "; ".join(errors))
        STATE.unlink()
        print("CI maintenance guard released", flush=True)


def main():
    try:
        (action,) = sys.argv[1:]
        {"enter": enter, "leave": leave}[action]()
    except Busy as error:
        print(f"Unattended upgrade deferred: {error}", flush=True)
        return 1
    except Exception as error:
        print(f"CI maintenance guard failed: {error}", file=sys.stderr, flush=True)
        return 255
    return 0


if __name__ == "__main__":
    sys.exit(main())
