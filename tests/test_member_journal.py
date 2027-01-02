"""Replay legacy member events and verify the compacted journal byte for byte."""

from contextlib import closing
from pathlib import Path
import os
import sqlite3
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from notes_compact import put, sealed

HEADER = b'RTMEMB01'


def row(kind, member=1, *, flags=b'', values=(), size=128):
    data = bytearray(size - 4)
    data[0] = ord(kind)
    put(data, 4, member)
    data[8 : 8 + len(flags)] = flags
    for offset, value in values:
        put(data, offset, value)
    return data


def account(member, name, pending=False):
    data = row('J' if pending else 'A', member, flags=name, values=[(88, 600000)])
    data[1] = int(pending)
    return data


def draft(kind, revision, body, *, member=1, parent=0, title=b'T'):
    size = 1152 if kind == 'D' else max(128, 116 + len(body))
    data = row(
        kind,
        member,
        size=size,
        values=[(8, 7), (12, parent), (16, revision), (20, len(title)), (24, len(body))],
    )
    data[1] = 1
    data[32 : 32 + len(title)] = title
    data[112 : 112 + len(body)] = body
    return data


def journal(events):
    return HEADER + b''.join(sealed(event) for event in events)


def compact(binary, source, raw, want=None):
    target = source.with_name('snapshot')
    assert not target.exists()
    if not source.exists() or source.read_bytes() != raw:
        source.write_bytes(raw)
    result = subprocess.run([binary, 'compact', source, target], capture_output=True, timeout=30)
    assert source.read_bytes() == raw
    if want is None:
        assert result.returncode == 1 and b'validate source' in result.stderr, result
        assert not target.exists()
    else:
        assert result.returncode == 0 and b'MEMBERS COMPACTED' in result.stdout, result
        assert target.read_bytes() == want
        target.unlink()


def snapshot_creation(binary, source):
    raw = journal([account(1, b'owner')])
    source.write_bytes(raw)
    existing = source.with_name('existing')
    existing.write_bytes(b'previous snapshot')
    targets = [existing, source]
    if os.name == 'posix':
        link = source.with_name('dangling')
        link.symlink_to('missing')
        targets.append(link)
    for target in targets:
        result = subprocess.run(
            [binary, 'compact', source, target], capture_output=True, timeout=30
        )
        assert result.returncode == 1 and b'compaction failed' in result.stderr, result
        assert source.read_bytes() == raw
        assert existing.read_bytes() == b'previous snapshot'
    if os.name == 'posix':
        assert link.is_symlink() and not link.exists()

    target = source.with_name('private')
    subprocess.run([binary, 'compact', source, target], check=True, capture_output=True, timeout=30)
    assert target.read_bytes() == journal(
        [account(1, b'owner'), row('L', values=[(8, 2), (16, 1)])]
    )
    if os.name == 'posix':
        assert target.stat().st_mode & 0o077 == 0
    print('PASS: private snapshot creation and refusal to overwrite input or existing output')


def credential_changes(owner):
    reset = row('Q', values=[(8, 2), (12, 123), (88, 600000)])
    reset[40:88] = bytes(range(48))
    change = row('P', values=[(88, 600000)])
    change[40:88] = bytes(range(48, 96))
    active = owner.copy()
    active[40:88] = change[40:88]
    return reset, change, active


def history():
    owner = account(1, b'owner')
    pending = account(2, b'pending', True)
    removed = account(3, b'removed')
    approval = row('V', 2, values=[(16, 1)])
    level = row('L', values=[(8, 3), (12, 1), (16, 1)])
    groups = row('G', values=[(8, 1), (24, 1)])
    move = row('g', values=[(8, 100), (12, 1)])
    reset, change, active = credential_changes(owner)
    preference = row('f', flags=bytes([1, 0, 1, 15]), values=[(12, 240), (16, 100)])
    chat = row('C', flags=b'\1')
    mute = row('M', flags=b'\1', values=[(12, 2)])
    notify = row('N', flags=b'\1')
    read = row('R', values=[(8, 4096), (12, 1)])
    body = b'current draft text\r\n'
    delete = row('X', 3, values=[(8, 3), (12, 1), (20, 1)])
    events = [
        owner,
        pending,
        removed,
        approval,
        level,
        groups,
        move,
        reset,
        change,
        row('F', flags=bytes([0, 1])),
        preference,
        chat,
        mute,
        notify,
        row('R', values=[(8, 4095), (12, 1)]),
        read,
        row('R', values=[(8, 4095)]),
        draft('D', 1, b'legacy\r\n'),
        draft('d', 2, body),
        delete,
        row('p', 2),
    ]
    expected = [
        active,
        account(2, b'pending'),
        removed,
        row('L', values=[(8, 3), (16, 1)]),
        row('G', values=[(20, 8), (24, 1)]),
        preference,
        chat,
        mute,
        notify,
        read,
        draft('d', 1, body),
        row('L', 2, values=[(8, 2), (16, 2)]),
        delete,
        row('p'),
    ]
    return journal(events), journal(expected)


def interleaved_snapshot(binary, source):
    accounts = [account(1, b'alpha'), account(2, b'beta'), account(3, b'gamma')]
    mute = row('M', flags=b'\1', values=[(12, 3)])
    first = row('R', values=[(8, 4096), (12, 1)])
    last = row('R', 3, values=[(8, 4095), (12, 1)])
    removal = row('X', 2, values=[(8, 4), (12, 3), (16, 45)])
    latest = b'large\r\n' * 170
    events = accounts + [
        draft('D', 1, b'old\r\n'),
        draft('d', 1, b'discard\r\n', member=2),
        last,
        draft('D', 1, b'short\r\n', member=3),
        mute,
        removal,
        row('p', 3),
        draft('d', 2, latest),
        first,
    ]
    # All names precede references. Keep drafts with their owners and the marker last.
    expected = journal(
        accounts
        + [
            row('L', values=[(8, 2), (16, 1)]),
            mute,
            first,
            draft('d', 1, latest),
            removal,
            row('L', 3, values=[(8, 2), (16, 3)]),
            last,
            draft('d', 1, b'short\r\n', member=3),
            row('p'),
        ]
    )
    compact(binary, source, journal(events), expected)
    compact(binary, source, expected, expected)
    print('PASS: interleaved drafts, retired owner, later actor and repeat snapshot')


def draft_lengths(binary, source):
    owner = account(1, b'owner')
    level = row('L', values=[(8, 2), (16, 1)])
    for length in (0, 2, 12, 13, 1024, 1025):
        body = b'b' * (length - 2) + b'\r\n' if length else b''
        record = draft('D' if length <= 1024 else 'd', 1, body)
        expected = journal([owner, level, draft('d', 1, body)])
        compact(binary, source, journal([owner, record]), expected)
        compact(binary, source, expected, expected)
    drop = row('D', values=[(16, 2)], size=1152)
    compact(binary, source, journal([owner, record, drop]), journal([owner, level]))


def damaged_records(binary, source):
    # Keep the fields valid. Only the checksum distinguishes an edited name or title.
    owner = account(1, b'owner')
    samples = [(journal([owner]), len(HEADER) + 8)]
    for kind, length in (('D', 2), ('d', 12), ('d', 13), ('d', 1025)):
        event = draft(kind, 1, b'b' * (length - 2) + b'\r\n')
        samples.append((journal([owner, event]), len(HEADER) + 128 + 32))
    for raw, field in samples:
        for offset in (field, -4, -1):
            damaged = bytearray(raw)
            damaged[offset] ^= 1
            compact(binary, source, bytes(damaged))
        compact(binary, source, raw[:-1])


def draft_replacement(binary, source):
    accounts = [account(1, b'owner'), account(2, b'other')]
    body = b'a' * (262144 - 2) + b'\r\n'
    long = draft('d', 1, body, parent=0x7FFFFFFE, title=b'T' * 80)
    small = b'b' * 9 + b'\r\n'
    # The second snapshot must not inherit any bytes from the first member.
    events = [
        long,
        draft('d', 1, body, member=2),
        draft('D', 2, small, member=2, parent=17),
    ]
    expected = journal(
        accounts
        + [
            row('L', values=[(8, 2), (16, 1)]),
            long,
            row('L', 2, values=[(8, 2), (16, 2)]),
            draft('d', 1, small, member=2, parent=17),
        ]
    )
    compact(binary, source, journal(accounts + events), expected)
    compact(binary, source, expected, expected)
    for offset in (33, 112 + len(small)):
        invalid = draft('d', 1, small)
        invalid[offset] = 1
        compact(binary, source, journal(accounts + [invalid]))


def draft_fields(binary, source):
    owner = account(1, b'owner')
    level = row('L', values=[(8, 2), (16, 1)])
    for kind in ('D', 'd'):
        stored = draft(kind, 1, b'\r\n')
        put(stored, 8, 10000)
        expected = draft('d', 1, b'\r\n')
        put(expected, 8, 10000)
        compact(binary, source, journal([owner, stored]), journal([owner, level, expected]))
        for offset, value in [(8, 0), (8, 10001), (12, 0xFFFFFFFF), (20, 81), (28, 1)]:
            bad = stored.copy()
            put(bad, offset, value)
            compact(binary, source, journal([owner, bad]))
        for offset, value in [(1, 2), (2, 1), (3, 1), (32, 31), (32, 127), (-1, 1)]:
            bad = stored.copy()
            bad[offset] = value
            compact(binary, source, journal([owner, bad]))
        # Removal has a revision but neither a target nor draft contents.
        drop = row(kind, values=[(16, 2)], size=len(stored) + 4)
        compact(binary, source, journal([owner, stored, drop]), journal([owner, level]))
        for offset in (8, 12, 20, 24):
            bad = drop.copy()
            put(bad, offset, 1)
            compact(binary, source, journal([owner, stored, bad]))


def notification_changes(binary, source):
    accounts = [account(1, b'owner'), account(2, b'other')]
    levels = [row('L', i, values=[(8, 2), (16, i)]) for i in (1, 2)]
    chat = row('C', flags=b'\1')
    mail = row('N', flags=b'\1')
    mute = row('M', flags=b'\1', values=[(12, 2)])
    unmute = row('M', values=[(12, 2)])
    # Repeated events are valid in older journals. C and M must not change N.
    events = [mail, chat, mute, row('C'), unmute, unmute, mail]
    compact(
        binary, source, journal(accounts + events), journal(accounts + [levels[0], mail, levels[1]])
    )
    events.extend([chat, row('N'), mute, mute])
    want = journal(accounts + [levels[0], chat, mute, levels[1]])
    compact(binary, source, journal(accounts + events), want)
    compact(binary, source, want, want)
    # Flag and padding are checked independently of target membership.
    for event in (chat, mail, mute):
        for offset in (1, 3, 8, 9, 11, 16, 123):
            invalid = event.copy()
            invalid[offset] = 2
            compact(binary, source, journal(accounts + [invalid]))
    for target in (0, 1, 3):
        invalid = mute.copy()
        put(invalid, 12, target)
        compact(binary, source, journal(accounts + [invalid]))
    for event in (chat, mail):
        invalid = event.copy()
        put(invalid, 12, 2)
        compact(binary, source, journal(accounts + [invalid]))


def rights_changes(binary, source):
    pending = account(1, b'pending', True)
    actor = account(2, b'actor')
    approval = row('V', values=[(16, 2), (20, 100)])
    groups = row('G', values=[(8, 1), (12, 2), (16, 4), (20, 8), (24, 2), (28, 101)])
    # A later L replaces only groups 1..32. The snapshot names the owner and omits timestamps.
    level = row('L', values=[(8, 5), (12, 1 << 31), (16, 2), (20, 102)])
    updated = row('G', values=[(8, 1 << 31), (12, 2), (16, 4), (20, 8), (24, 1)])
    want = journal(
        [
            account(1, b'pending'),
            actor,
            row('L', values=[(8, 5), (12, 1 << 31), (16, 1)]),
            updated,
            row('L', 2, values=[(8, 2), (16, 2)]),
        ]
    )
    compact(binary, source, journal([pending, actor, approval, groups, level]), want)
    compact(binary, source, want, want)
    for event, offset in ((approval, 16), (level, 16), (groups, 24)):
        invalid = event.copy()
        put(invalid, offset, 3)
        compact(binary, source, journal([pending, actor, invalid]))


def rights_record_limits(binary, source):
    # All four record types accept the final second of year 9999. The owner
    # and actor differ, and the move uses a source larger than the account count.
    pending = account(1, b'pending', True)
    actor = account(2, b'actor')
    events = [
        row('V', values=[(16, 2)]),
        row('G', values=[(8, 1), (20, 15), (24, 2)]),
        row('L', values=[(8, 5), (12, 2), (16, 2)]),
        row('g', 100, values=[(8, 1), (12, 2)]),
    ]
    offsets = (20, 28, 20, 16)
    for event, offset in zip(events, offsets):
        event[offset : offset + 8] = (253402300799).to_bytes(8, 'little')
    expected = journal(
        [
            account(1, b'pending'),
            actor,
            row('L', values=[(8, 5), (12, 3), (16, 1)]),
            row('G', values=[(8, 3), (20, 7), (24, 1)]),
            row('L', 2, values=[(8, 2), (16, 2)]),
        ]
    )
    prefix = [pending, actor]
    compact(binary, source, journal(prefix + events), expected)
    for event, offset in zip(events, offsets):
        for index in (1, 3, offset + 8, 123):
            bad = event.copy()
            bad[index] = 1
            compact(binary, source, journal([*prefix, bad]))
        for index, value in ((offset, 253402300800), (offset - 4, 0), (offset - 4, 3)):
            bad = event.copy()
            size = 8 if index == offset else 4
            bad[index : index + size] = value.to_bytes(size, 'little')
            compact(binary, source, journal([*prefix, bad]))
        prefix.append(event)


def group_and_mute_limits(binary, source):
    accounts = [account(i, f'm{i}'.encode()) for i in range(1, 35)]
    levels = [row('L', i, values=[(8, 2), (16, i)]) for i in range(1, 35)]
    mutes = [row('M', flags=b'\1', values=[(12, i)]) for i in range(2, 35)]
    compact(binary, source, journal(accounts + mutes))
    # Repeating a mute consumes no slot. A removal frees its position for the next target.
    events = accounts + mutes[:-1] + [mutes[0], row('M', values=[(12, 2)]), mutes[-1]]
    expected = accounts + levels[:1] + mutes[-2:0:-1] + [mutes[-1]] + levels[1:]
    compact(binary, source, journal(events), journal(expected))

    # Move through words 0..3 and back. A migration names groups, not member IDs.
    events = accounts[:2] + [row('G', i, values=[(8, 1 << 31), (24, 1)]) for i in (1, 2)]
    for start, end in ((32, 33), (33, 96), (96, 100), (100, 1)):
        events.append(row('g', start, values=[(8, end), (12, 1)]))
    expected = accounts[:2] + [row('L', i, values=[(8, 2), (12, 1), (16, i)]) for i in (1, 2)]
    compact(binary, source, journal(events), journal(expected))


def legacy_preferences(binary, source):
    owner = account(1, b'owner')
    level = row('L', values=[(8, 2), (16, 1)])
    first = row('f', flags=bytes([1, 0, 1, 3]), values=[(12, 20), (16, 5)])
    last = row('F', flags=bytes([0, 1]))
    expected = first.copy()
    expected[8:10] = last[8:10]
    compact(binary, source, journal([owner, first, last]), journal([owner, level, expected]))
    # A legacy-only account stays legacy. A later full record replaces every field.
    full = row('f', flags=bytes([1, 0, 0, 15]), values=[(12, 240), (16, 100)])
    for events, result in (
        ([last], last),
        ([last, first], first),
        ([first, last, full], full),
        ([full, last, last], row('f', flags=bytes([0, 1, 0, 15]), values=[(12, 240), (16, 100)])),
    ):
        snapshot = journal([owner, level, result])
        compact(binary, source, journal([owner, *events]), snapshot)
        compact(binary, source, snapshot, snapshot)

    # A malformed successor must not produce even a partial snapshot.
    for bad in (
        row('F', flags=bytes([0, 1, 1])),
        row('f', flags=bytes([1, 1, 2, 0]), values=[(12, 80), (16, 24)]),
        row('f', flags=bytes([1, 1, 1, 16]), values=[(12, 80), (16, 24)]),
        row('f', values=[(12, 0), (16, 24)]),
        row('f', values=[(12, 80), (16, 0)]),
        row('f', values=[(12, 80), (16, 24), (20, 1)]),
    ):
        compact(binary, source, journal([owner, first, bad]))

    # Re-seal malformed preferences so replay checks the fields and padding.
    for event, offsets in ((last, (1, 3, 8, 9, 10, 123)), (full, (1, 3, 8, 9, 20, 123))):
        for offset in offsets:
            bad = event.copy()
            bad[offset] = 2
            compact(binary, source, journal([owner, first, bad]))
    for columns, rows in ((19, 5), (241, 5), (20, 4), (20, 101)):
        bad = row('f', values=[(12, columns), (16, rows)])
        compact(binary, source, journal([owner, first, bad]))


def read_pages(binary, source):
    accounts = [account(1, b'owner'), account(2, b'applicant', True)]
    articles = [1, 3, 7, 8, 4095, 4096, 4103, 4104, 12288, 12289]
    seen = [row('R', values=[(8, article), (12, 1)]) for article in articles]
    other = row('R', 2, values=[(8, 4095), (12, 1)])
    clear = row('R', values=[(8, 12289)])
    events = accounts + [other] + seen[::-1] + [seen[0], clear]
    expected = accounts + [row('L', values=[(8, 2), (16, 1)])] + seen[:-1]
    expected += [row('L', 2, values=[(8, 2), (16, 2)]), other]
    compact(binary, source, journal(events), journal(expected))
    compact(binary, source, journal(expected), journal(expected))


def credential_record_limits(binary, source):
    level = row('L', values=[(8, 2), (16, 1)])
    for pending in (False, True):
        user = account(1, b'owner', pending)
        legacy = user.copy()
        # A/J ignore unused bytes, even after the first NUL of the login field.
        legacy[2] = legacy[3] = legacy[39] = legacy[92] = legacy[123] = 1
        compact(binary, source, journal([legacy]), journal([user, level]))
        for offset in (1, 88, 91):
            invalid = user.copy()
            invalid[offset] ^= 1
            compact(binary, source, journal([invalid]))

    owner = account(1, b'owner')
    last = 253402300799
    change = row('P', values=[(88, 600000)])
    reset = row('Q', values=[(8, 1), (12, last & 0xFFFFFFFF), (16, last >> 32), (88, 600000)])
    for event, reserved in ((change, 8), (reset, 20)):
        event[40:88] = bytes(range(1, 49))
        updated = owner.copy()
        updated[40:88] = event[40:88]
        compact(binary, source, journal([owner, event]), journal([updated, level]))
        for offset in (1, 3, reserved, 39, 88, 91, 92, 123):
            invalid = event.copy()
            invalid[offset] ^= 1
            compact(binary, source, journal([owner, invalid]))
    for actor, when in ((0, 1), (2, 1), (1, 0), (1, last + 1)):
        invalid = reset.copy()
        put(invalid, 8, actor)
        put(invalid, 12, when & 0xFFFFFFFF)
        put(invalid, 16, when >> 32)
        compact(binary, source, journal([owner, invalid]))


def removal_and_read_limits(binary, source):
    owner = account(1, b'owner')
    actor = account(2, b'actor')
    accounts = [owner, actor]
    level = row('L', 2, values=[(8, 2), (16, 2)])
    last = 253402300799
    for when in (0, last):
        removal = row('X', values=[(8, 4), (12, 2), (16, when & 0xFFFFFFFF), (20, when >> 32)])
        compact(binary, source, journal(accounts + [removal]), journal(accounts + [removal, level]))
    for offset in (1, 3, 9, 11, 24, 123):
        invalid = removal.copy()
        invalid[offset] = 1
        compact(binary, source, journal(accounts + [invalid]))
    for offset, value in ((8, 0), (8, 5), (12, 3), (16, (last + 1) & 0xFFFFFFFF)):
        invalid = removal.copy()
        put(invalid, offset, value)
        compact(binary, source, journal(accounts + [invalid]))

    # Only the flag byte of a legacy read event is significant after the article ID.
    read = row('R', values=[(8, 4096), (12, 1)])
    legacy = read.copy()
    legacy[1] = legacy[13] = legacy[123] = 255
    expected = journal([owner, row('L', values=[(8, 2), (16, 1)]), read, row('p')])
    compact(binary, source, journal([owner, legacy, row('p')]), expected)
    for article in (0, 0x7FFFFFFF, 0xFFFFFFFF):
        compact(binary, source, journal([owner, row('R', values=[(8, article)])]))
    for offset in (1, 3, 8, 123):
        invalid = row('p')
        invalid[offset] = 1
        compact(binary, source, journal([owner, invalid]))


def removed_member_history(binary, source):
    actor = account(2, b'actor')
    level = row('L', 2, values=[(8, 2), (16, 2)])
    marker = row('p', 2)
    read = row('R', values=[(8, 4096), (12, 1)])
    other = row('R', 2, values=[(8, 8191), (12, 1)])
    for kind in range(1, 5):
        owner = account(1, b'x' * 32, kind <= 2)
        credentials = owner.copy()
        credentials[40:88] = bytes(range(1, 49))
        removal = row('X', values=[(8, kind), (12, 2), (16, 123), (20, 1)])
        # Preserve the actor and both timestamp words, but not credentials or read flags.
        events = [credentials, actor, marker, read, other, removal]
        expected = journal([owner, actor, removal, level, other, row('p')])
        compact(binary, source, journal(events), expected)
        compact(binary, source, expected, expected)
        compact(binary, source, journal(events + [removal]))
        invalid = removal.copy()
        invalid[8] = 3 if kind <= 2 else 1
        compact(binary, source, journal([credentials, actor, invalid]))


def rejected(binary, source):
    owner = account(1, b'owner')
    for bad in (
        account(2, b'owner'),
        account(3, b'gap'),
        row('V', values=[(16, 1)]),
        row('L', values=[(16, 2)]),
        row('G', values=[(20, 16), (24, 1)]),
        row('g', values=[(8, 1), (12, 1)]),
        row('f', values=[(12, 241), (16, 24)]),
        row('F', flags=bytes([0, 2])),
        row('C', values=[(12, 1)]),
        row('M', values=[(12, 1)]),
        row('N', flags=b'\2'),
        row('R', values=[(8, 1), (12, 2)]),
        row('X', flags=b'\1', values=[(12, 1)]),
        row('P', values=[(88, 1)]),
        row('Q', values=[(8, 1), (88, 600000)]),
        row('p', values=[(8, 1)]),
        draft('D', 1, b'bad\n'),
        draft('d', 1, b'bad\r'),
        draft('d', 1, b'bad\0\r\n'),
        draft('d', 1, b'bad\x7f\r\n'),
        draft('d', 1, b'no final line break'),
        row('d', values=[(16, 1), (24, 0xFFFFFFFF)]),
        row('D', values=[(16, 1), (24, 1025)]),
        row('d', values=[(16, 1), (8, 1)]),
        draft('d', 2, b'gap\r\n'),
        row('?'),
    ):
        compact(binary, source, journal([owner, bad]))
    valid = journal([owner, draft('d', 1, b'long enough for continuation\r\n')])
    compact(binary, source, valid[:-1])
    compact(binary, source, valid[:-1] + bytes([valid[-1] ^ 1]))
    compact(binary, source, valid[:100])


def live_removals(binary):
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / 'members'
        rows = [account(i, f'user{i}'.encode(), i in (1, 2, 5)) for i in range(1, 161)]
        original = journal(rows)
        source.write_bytes(original)
        subprocess.run([binary, source, 'remove'], check=True)
        saved = source.read_bytes()
        for pos, (user, kind) in enumerate(((1, 1), (2, 2), (3, 3), (4, 4), (160, 3))):
            event = row('X', user, values=[(8, kind), (12, 160)])
            offset = len(original) + pos * 128
            event[16:24] = saved[offset + 16 : offset + 24]
            rows.append(event)
        assert saved == journal(rows)
        reopened = Path(tmp) / 'replay'
        reopened.write_bytes(saved)
        subprocess.run([binary, reopened, 'removed'], check=True)
        assert reopened.read_bytes() == saved
        print('PASS: application and member removals, retired actor and independent replay')


def live_notifications(binary):
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / 'members'
        # More accounts than index cells, including a pending and a retired target.
        rows = [account(i, f'user{i}'.encode(), i == 2) for i in range(1, 161)]
        rows.append(row('X', 3, values=[(8, 4), (12, 1), (16, 123)]))
        # Existing journals can contain duplicate receive flags and absent unmute events.
        rows.extend([row('N'), row('N'), row('C'), row('C'), row('M', values=[(12, 160)])])
        source.write_bytes(journal(rows))
        subprocess.run([binary, source], check=True)
        rows.extend(row('M', flags=b'\1', values=[(12, i)]) for i in range(2, 34))
        rows.extend(
            [
                row('M', values=[(12, 2)]),
                row('M', flags=b'\1', values=[(12, 160)]),
                row('C', flags=b'\1'),
                row('N', flags=b'\1'),
                row('C'),
                row('N'),
            ]
        )
        assert source.read_bytes() == journal(rows)
        print('PASS: mute targets, slot reuse, notification snapshots and reopen')


def live_names(binary):
    with tempfile.TemporaryDirectory() as tmp:
        first = Path(tmp) / 'first'
        second = Path(tmp) / 'second'
        a = journal([account(1, b'owner'), account(2, b'other')])
        b = journal([account(1, b'other'), account(2, b'owner')])
        first.write_bytes(a)
        second.write_bytes(b)
        subprocess.run([binary, first, 'names', second], check=True)
        assert first.read_bytes() == a and second.read_bytes() == b
        # Replace both originals with equal-length journals, keeping their old checkpoints.
        first.write_bytes(b)
        second.write_bytes(a)
        subprocess.run([binary, second, 'names', first], check=True)
        assert first.read_bytes() == b and second.read_bytes() == a
        print('PASS: member login names follow the open journal across repeated switches')


def mismatched_checkpoints(binary, source):
    # Neither index is authoritative, even when its own signature still matches.
    accounts = source.with_name(source.name + '.accounts-index.sqlite')
    reads = source.with_name(source.name + '.read-index.sqlite')
    changes = (
        'UPDATE checkpoint SET metadata=zeroblob(8)',
        'UPDATE checkpoint SET signature=zeroblob(32)',
        'UPDATE checkpoint SET cellsize=cellsize+1',
        'UPDATE checkpoint SET format=format+1',
    )
    for stale in (reads, accounts):
        for change in changes:
            with closing(sqlite3.connect(stale)) as db, db:
                assert db.execute(change).rowcount == 1
            with closing(sqlite3.connect(accounts)) as db, db:
                assert db.execute('DELETE FROM names').rowcount == 2
            with closing(sqlite3.connect(reads)) as db, db:
                assert db.execute('DELETE FROM cells').rowcount > 0
            subprocess.run([binary, source, 'seen'], check=True)
    print('PASS: mismatched member checkpoints rebuild both login names and read pages')


def checkpoint_signature(source):
    signatures = set()
    for suffix in ('accounts-index', 'read-index'):
        path = source.with_name(f'{source.name}.{suffix}.sqlite')
        with closing(sqlite3.connect(path)) as db:
            (signature,) = db.execute('SELECT signature FROM checkpoint WHERE id=1').fetchone()
            assert len(signature) == 32
            signatures.add(signature)
    assert len(signatures) == 1
    return signatures.pop()


def failed_member_replay(memberctl, binary):
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / 'members'
        source.write_bytes(journal([account(1, b'owner'), account(2, b'other')]))
        subprocess.run([binary, source, 'mark'], check=True)
        original = source.read_bytes()
        indexes = [Path(f'{source}.{kind}-index.sqlite') for kind in ('accounts', 'read')]
        saved = [path.read_bytes() for path in indexes]
        # Replay a different account and a read flag before hitting a truncated record.
        partial = journal([account(1, b'partial'), row('R', values=[(8, 7), (12, 1)])])
        for damaged in (partial + b'A', b'bad'):
            compact(memberctl, source, damaged)
            assert [path.read_bytes() for path in indexes] == saved
            subprocess.run([binary, source, 'reject'], check=True)
            assert source.read_bytes() == damaged
            assert [path.read_bytes() for path in indexes] == saved
        source.write_bytes(original)
        subprocess.run([binary, source, 'seen'], check=True)
        print('PASS: failed member replay releases both indexes without replacing checkpoints')


def live_seen(binary):
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / 'members'
        reopened = Path(tmp) / 'reopened'
        rows = [account(1, b'owner'), account(2, b'other')]
        source.write_bytes(journal(rows))
        subprocess.run([binary, source, 'mark'], check=True)
        for article in (0x7FFFFFFE, 12287, 8192, 4097, 4096, 4095, 8, 7, 1):
            rows.append(row('R', values=[(8, article), (12, 1)]))
        rows.append(row('R', 2, values=[(8, 4096), (12, 1)]))
        rows.append(row('R', values=[(8, 4096)]))
        expected = journal(rows)
        assert source.read_bytes() == expected
        # Closing after updates must hash the final bytes, just like a read-only reopen.
        signature = checkpoint_signature(source)
        subprocess.run([binary, source, 'seen'], check=True)
        assert checkpoint_signature(source) == signature
        assert source.read_bytes() == expected
        reopened.write_bytes(expected)
        subprocess.run([binary, reopened, 'seen'], check=True)
        mismatched_checkpoints(binary, reopened)
        assert reopened.read_bytes() == expected
        print('PASS: read flags across member and page boundaries, exact journal and replay')


def seed_owner(source):
    owner = account(1, b'owner')
    source.write_bytes(journal([owner]))
    return owner


def live_preferences(binary):
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / 'members'
        target = Path(tmp) / 'snapshot'
        owner = seed_owner(source)
        subprocess.run([binary, source, 'preferences', target], check=True)
        full = row('f', flags=bytes([1, 0, 1, 9]), values=[(12, 132), (16, 43)])
        legacy = row('F', flags=bytes([0, 1]))
        level = row('L', values=[(8, 2), (16, 1)])
        merged = row('f', flags=bytes([0, 1, 1, 9]), values=[(12, 132), (16, 43)])
        for path, expected in (
            (source, journal([owner, full, legacy])),
            (target, journal([owner, level, merged])),
        ):
            assert path.read_bytes() == expected
            subprocess.run([binary, path, 'verify-preferences'], check=True)
            assert path.read_bytes() == expected
        print('PASS: full and legacy preferences, no-op writes, merged snapshot and replay')


def live_drafts(binary):
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / 'members'
        target = Path(tmp) / 'snapshot'
        owner = seed_owner(source)
        subprocess.run([binary, source, 'drafts', target], check=True)
        rows = [owner]
        for revision, size in enumerate((1024, 1025, 262144), 1):
            body = b'b' * (size - 2) + b'\r\n'
            rows.append(draft('D' if size <= 1024 else 'd', revision, body))
        rows.append(row('R', values=[(8, 4096), (12, 1)]))
        assert source.read_bytes() == journal(rows)
        level = row('L', values=[(8, 2), (16, 1)])
        assert target.read_bytes() == journal([owner, level, draft('d', 1, body)])
        print('PASS: live fixed and extended drafts, snapshot and subsequent append')


def replaced_draft(binary):
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / 'members'
        owner = seed_owner(source)
        subprocess.run([binary, source, 'erase'], check=True)
        saved = draft('D', 1, b'reply\r\n', parent=3, title=b't' * 80)
        put(saved, 8, 5)
        erased = row('D', values=[(16, 2)], size=1152)
        assert source.read_bytes() == journal([owner, saved, erased])
        reopened = Path(tmp) / 'replay'
        reopened.write_bytes(source.read_bytes())
        subprocess.run([binary, reopened, 'replace'], check=True)
        final = draft('D', 3, b'', parent=3, title=b'short')
        put(final, 8, 5)
        assert reopened.read_bytes() == journal([owner, saved, erased, final])
        print('PASS: draft removal, stale revision, independent replay and new empty body')


def live_rights(binary):
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / 'members'
        initial = journal([account(i, f'user{i}'.encode(), i == 1) for i in range(1, 161)])
        source.write_bytes(initial)
        subprocess.run([binary, source, 'rights'], check=True)
        raw = source.read_bytes()
        expected = [
            (row('V', values=[(16, 160)]), 20),
            (row('G', values=[(20, 8), (24, 160)]), 28),
            (row('L', values=[(8, 4), (12, 1), (16, 160)]), 20),
            (row('G', 160, values=[(8, 1 << 31), (24, 160)]), 28),
        ]
        assert raw.startswith(initial) and len(raw) == len(initial) + len(expected) * 128
        for i, (event, stamp) in enumerate(expected):
            start = len(initial) + i * 128
            event[stamp : stamp + 8] = raw[start + stamp : start + stamp + 8]
            assert raw[start : start + 128] == sealed(event)
        subprocess.run([binary, source, 'verify-rights'], check=True)
        assert source.read_bytes() == raw
        print('PASS: distant rights actor, approval, group and level changes and reopen')


def group_snapshot_fixture(tmp):
    source = Path(tmp) / 'members'
    target = Path(tmp) / 'snapshot'
    accounts = [account(1, b'owner'), account(2, b'actor')]
    return source, target, accounts


def live_groups(binary):
    with tempfile.TemporaryDirectory() as tmp:
        source, target, accounts = group_snapshot_fixture(tmp)
        source.write_bytes(journal(accounts))
        subprocess.run([binary, source, 'groups', target], check=True)
        assert source.read_bytes()[8::128] == b'AA' + b'G' * 9 + b'L'
        level = row('L', values=[(8, 3), (12, 2), (16, 1)])
        groups = row('G', values=[(8, 2), (12, 1), (16, 0x80000001), (20, 9), (24, 1)])
        actor = row('L', 2, values=[(8, 2), (16, 2)])
        assert target.read_bytes() == journal(accounts + [level, groups, actor])
        print('PASS: live group word boundaries, duplicate changes and snapshot')


def live_moves(binary):
    with tempfile.TemporaryDirectory() as tmp:
        source, target, accounts = group_snapshot_fixture(tmp)
        initial = journal(accounts + [row('G', i, values=[(8, 1 << 31), (24, 1)]) for i in (1, 2)])
        source.write_bytes(initial)
        subprocess.run([binary, source, 'move', target], check=True)
        raw = source.read_bytes()
        assert raw.startswith(initial) and len(raw) == len(initial) + 4 * 128
        for i, (old, new) in enumerate(((32, 33), (33, 64), (64, 100), (100, 1))):
            start = len(initial) + i * 128
            expected = row('g', old, values=[(8, new), (12, 2)])
            expected[16:24] = raw[start + 16 : start + 24]
            assert raw[start : start + 128] == sealed(expected)
        levels = [row('L', i, values=[(8, 2), (12, 1), (16, i)]) for i in (1, 2)]
        assert target.read_bytes() == journal(accounts + levels)
        print('PASS: live group moves across words, reserved bytes and snapshot')


def member_keys(binary):
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / 'members'
        source.write_bytes(
            journal(
                [
                    account(1, b'owner'),
                    account(2, b'other'),
                    account(3, b'waiting', True),
                    account(4, b'retired'),
                    row('X', 4, values=[(8, 3), (12, 4), (16, 123)]),
                ]
            )
        )
        keys = Path(tmp) / 'keys'
        proof = '0123456789abcdef' * 4
        valid = f'# comment\n 1\t{proof} # owner\r\n3 {proof}\n4 {proof}\n'
        keys.write_bytes(valid.encode())
        keys.chmod(0o600)
        subprocess.run([binary, source, 'keys', keys], check=True)
        # Even after a match, a malformed later entry invalidates the whole list.
        for bad in (proof.upper(), proof[:-1], proof + '1', proof + ' extra'):
            keys.write_bytes(f'{valid}2 {bad}\n'.encode())
            subprocess.run([binary, source, 'invalid-keys', keys], check=True)
        print('PASS: member key list and malformed trailing entries')


def live_accounts(binary):
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / 'members'
        subprocess.run([binary, source, 'create'], check=True)
        # A distinct path forces a rebuild without either SQLite checkpoint.
        copy = Path(tmp) / 'replay'
        raw = source.read_bytes()
        assert raw[:8] == HEADER and raw[8::128] == b'AAXJ'
        copy.write_bytes(raw)
        subprocess.run([binary, copy, 'replay'], check=True)
        approved = copy.read_bytes()
        assert approved.startswith(raw) and approved[8::128] == b'AAXJV'
        print('PASS: live and replayed accounts, skipped retired ID and approval')

        subprocess.run([binary, copy, 'change'], check=True)
        changed = copy.read_bytes()
        assert changed.startswith(approved) and len(changed) == len(approved) + 256
        for kind, data in [('P', changed[-256:-128]), ('Q', changed[-128:])]:
            expected = row(kind, values=[(88, 600000)])
            if kind == 'Q':
                put(expected, 8, 3)
                expected[12:20] = data[12:20]
                assert int.from_bytes(data[12:20], 'little') > 0
            expected[40:88] = data[40:88]
            assert sealed(expected) == data
        reopened = Path(tmp) / 'after-change'
        reopened.write_bytes(changed)
        subprocess.run([binary, reopened, 'verify-change'], check=True)
        assert reopened.read_bytes() == changed
        print('PASS: self-change and operator reset, journal layout and independent reopen')


def run(binary):
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / 'members'
        snapshot_creation(binary, source)
        interleaved_snapshot(binary, source)
        raw, expected = history()
        compact(binary, source, raw, expected)
        compact(binary, source, raw, expected)
        for suffix in ('read-index', 'accounts-index'):
            source.with_suffix(f'.{suffix}.sqlite').unlink()
            compact(binary, source, raw, expected)
        compact(binary, source, expected, expected)
        compact(binary, source, HEADER, HEADER)
        compact(binary, source, HEADER[:-1])
        compact(binary, source, b'RTMEMB02')
        compact(binary, source, raw[:135])
        compact(binary, source, raw[:135] + bytes([raw[135] ^ 1]))
        group_and_mute_limits(binary, source)
        rights_changes(binary, source)
        rights_record_limits(binary, source)
        notification_changes(binary, source)
        legacy_preferences(binary, source)
        draft_lengths(binary, source)
        damaged_records(binary, source)
        draft_replacement(binary, source)
        draft_fields(binary, source)
        read_pages(binary, source)
        credential_record_limits(binary, source)
        removal_and_read_limits(binary, source)
        removed_member_history(binary, source)
        rejected(binary, source)
    print('PASS: member journal replay, repeat compaction, legacy drafts and invalid events')


if __name__ == '__main__':
    run(Path(sys.argv[1]).resolve())
    if len(sys.argv) >= 3:
        live_notifications(Path(sys.argv[2]).resolve())
    if len(sys.argv) >= 4:
        live_accounts(Path(sys.argv[3]).resolve())
        live_removals(Path(sys.argv[3]).resolve())
        live_names(Path(sys.argv[3]).resolve())
        live_seen(Path(sys.argv[3]).resolve())
        failed_member_replay(Path(sys.argv[1]).resolve(), Path(sys.argv[3]).resolve())
        live_preferences(Path(sys.argv[3]).resolve())
        live_drafts(Path(sys.argv[3]).resolve())
        replaced_draft(Path(sys.argv[3]).resolve())
        live_rights(Path(sys.argv[3]).resolve())
        live_groups(Path(sys.argv[3]).resolve())
        live_moves(Path(sys.argv[3]).resolve())
        member_keys(Path(sys.argv[3]).resolve())
