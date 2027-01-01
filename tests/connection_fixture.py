"""Cleanup for test connections whose shutdown order matters."""

from concurrent.futures import Future
from contextlib import ExitStack, closing, contextmanager
import threading


def close_in_order(connections):
    """Attempt every close in the supplied order, propagating cleanup errors."""
    with ExitStack() as pending:
        _schedule_closes(pending, connections)


def _schedule_closes(pending, connections):
    for connection in reversed(connections):
        pending.callback(connection.close)


@contextmanager
def connection_group():
    """Collect opened clients and close them in registration order, even on failure."""
    clients = []
    # Keep the stack around setup so a cleanup error retains the original exception.
    with ExitStack() as pending:
        try:
            yield clients
        finally:
            _schedule_closes(pending, clients)


@contextmanager
def tracked_connections():
    """Register each opened connection immediately, then close them in registration order."""
    with connection_group() as clients:

        def track(client):
            clients.append(client)
            return client

        yield track


@contextmanager
def station_client(server, factory):
    """Own a single connection and its server, including connection failure."""
    with closing(server), closing(factory(server.port)) as client:
        yield client


def _connect(clients, factory, port, count):
    for _ in range(count):
        clients.append(factory(port))


@contextmanager
def connected_clients(factory, port, count):
    """Open a group before login and close even a partially connected group in order."""
    with connection_group() as clients:
        _connect(clients, factory, port, count)
        yield clients


@contextmanager
def crash_with_clients(server, factory, count):
    """Stop the writer before any disconnect can update the logs under test."""
    with connection_group() as clients:
        try:
            _connect(clients, factory, server.port, count)
            yield clients
        finally:
            server.close(crash=True)


def retire_client(clients, current):
    """Remove by identity before closing, so cleanup never retries a failed close."""
    position = next(i for i, client in enumerate(clients) if client is current)
    clients.pop(position).close()
    return position


def reconnect_client(clients, current, factory, port):
    """Drop the old connection before opening its replacement in the same position."""
    position = retire_client(clients, current)
    replacement = factory(port)
    clients.insert(position, replacement)
    return replacement


def startup_lines(stream, *, timeout):
    """Return one line (including EOF), or an empty list only on deadline expiry."""
    result = Future()

    def read():
        try:
            result.set_result(stream.readline())
        except BaseException as error:
            result.set_exception(error)

    reader = threading.Thread(target=read, daemon=True)
    reader.start()
    reader.join(timeout)
    return [result.result()] if result.done() else []


def read_peer_line(stream, *, timeout):
    '''Wait for one startup line. The caller owns shutdown and the pipe on failure.'''
    lines = startup_lines(stream, timeout=timeout)
    if not lines:
        raise TimeoutError('test peer did not announce readiness')
    return lines[0]


def stop_peer(proc, *, terminate_first, initial_timeout=5):
    """Reap the test peer, retaining failures from the original stop attempt."""
    try:
        if terminate_first:
            proc.terminate()
        else:
            proc.kill()
        proc.wait(timeout=initial_timeout)
    except BaseException:
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=5)
        raise


def receive_exact(s, n):
    """Read one fixed-width reply, including when TCP splits it across packets."""
    data = b''
    while len(data) < n:
        chunk = s.recv(n - len(data))
        assert chunk
        data += chunk
    return data
