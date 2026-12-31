"""Ephemeral identities and one-board peer lists for local link tests."""

from link_store import Ed25519PrivateKey, identity, public_bytes


def station_keys(count):
    keys = [Ed25519PrivateKey.generate() for _ in range(count)]
    ids = [identity(k.public_key()) for k in keys]
    return keys, ids


def board_origins(keys, ids, board):
    return {
        n: {'public': public_bytes(k.public_key()), 'boards': {board}} for n, k in zip(ids, keys)
    }


def other_stations(origins, local_id):
    return {n: v for n, v in origins.items() if n != local_id}
