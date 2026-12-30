"""Stream domain rows from SQLite schemas 2 through 5, one body at a time."""

from contextlib import closing
import hashlib
import struct

TABLES = {1: 'article_records', 2: 'mail_records', 3: 'member_records'}
TABLES.update(
    enumerate(
        (
            'profile_events',
            'board_access_events',
            'download_events',
            'userlog_events',
            'chat_events',
            'activity_events',
            'board_policy_events',
            'catalog_events',
            'sigop_events',
            'board_move_events',
            'userlog_lock_events',
            'moderation_events',
            'content_events',
        ),
        4,
    )
)
TABLES[17] = 'vault_records'


# LNVLT001 uses a file digest inside entries and a separate checksum on every row.
# Keep the on-disk sizes aligned with src/vault_frame.h.
VAULT_PAYLOAD_BYTES = 608
VAULT_CHECKSUM_BYTES = 32
VAULT_RECORD_BYTES = VAULT_PAYLOAD_BYTES + VAULT_CHECKSUM_BYTES
VAULT_FILE_HASH_OFFSET = 20
VAULT_FILE_HASH_BYTES = 32


def _vault_layout(event, ident, size, created, digest, checksum):
    """Validate scalar columns and select the entry and category fields before packing."""
    if (
        any(type(x) is not int or x < 0 for x in (event, ident, size, created))
        or not 1 <= event <= 255
        or ident > 2147483647
        or size > 0xFFFFFFFF
        or created > 0x7FFFFFFFFFFFFFFF
    ):
        raise ValueError('Invalid vault fields')
    tag = chr(event)
    entry = tag in 'ADRar'
    if not entry and tag not in 'BnoijkpvCHPXESFOTNQ':
        raise ValueError('Invalid vault event')
    if (
        not isinstance(digest, bytes)
        or len(digest) != (VAULT_FILE_HASH_BYTES if entry else 0)
        or not isinstance(checksum, bytes)
        or len(checksum) != VAULT_CHECKSUM_BYTES
    ):
        raise ValueError('Invalid vault digest')
    if not entry and size:
        raise ValueError('Unexpected vault size')
    return entry, tag in 'ar'


def vault_encode(row):
    (
        event,
        ident,
        size,
        created,
        digest,
        name,
        description,
        publisher,
        category,
        actor,
        text,
        checksum,
    ) = row
    entry, has_category = _vault_layout(event, ident, size, created, digest, checksum)
    r = bytearray(VAULT_RECORD_BYTES)
    r[0] = event
    struct.pack_into('<I', r, 4, ident)
    struct.pack_into('<Q', r, 12 if entry else 8, created)
    if entry:
        struct.pack_into('<I', r, 8, size)
        r[VAULT_FILE_HASH_OFFSET : VAULT_FILE_HASH_OFFSET + VAULT_FILE_HASH_BYTES] = digest
    # The entry and activity layouts overlap. Validate even unused columns
    # but write lengths and bytes only for the fields owned by this event.
    for value, used, at, length_at, maximum in (
        (name, entry, 60, 52, 100),
        (description, entry, 188, 56, 240),
        (publisher, entry, 444, 524, 79),
        (category, has_category, 532, 528, 48),
        (actor, not entry, 24, 16, 79),
        (text, not entry, 104, 20, 240),
    ):
        if not isinstance(value, str):
            raise ValueError('Invalid vault text type')
        value = value.encode('utf8')
        if len(value) > maximum or b'\0' in value or (not used and value):
            raise ValueError('Invalid vault text')
        if used:
            struct.pack_into('<I', r, length_at, len(value))
            r[at : at + len(value)] = value
    if hashlib.sha256(r[:VAULT_PAYLOAD_BYTES]).digest() != checksum:
        raise ValueError('Vault checksum mismatch')
    r[VAULT_PAYLOAD_BYTES:] = checksum
    return bytes(r)


def _record_checksum(record):
    """Both stream formats reserve the last four bytes for the checksum."""
    value = 2166136261
    for c in record[:-4]:
        value = ((value ^ c) * 16777619) & 0xFFFFFFFF
    return value


def event_encode(kind, row):
    stream, offset, event, sequence, actor, target, created, text, checksum, flags, context = row
    text = text.encode('utf8') if isinstance(text, str) else text
    if kind == 15:  # moderation
        size, maximum = 32, 0
        actor_at, created_at = 16, 20
    elif kind == 16:  # content
        size, maximum = 512, 320
        actor_at, created_at = 12, 340
    else:
        size, maximum = 4096, 3000
        actor_at, created_at = 8, 16
    if (
        not 0 < event < 256
        or flags not in ((0, 1) if kind >= 15 else (0,))
        or len(text) > maximum
        or b'\0' in text
    ):
        raise ValueError('Invalid event row')
    r = bytearray(size)
    r[0] = event
    r[1] = flags

    def put(at, n):
        struct.pack_into('<I', r, at, n)

    put(4, sequence)
    put(8 if kind >= 15 else 12, target)
    put(actor_at, actor)
    struct.pack_into('<Q', r, created_at, created)
    if kind >= 15:
        put(12 if kind == 15 else 348, context)
    if kind != 15:
        length_at = 16 if kind == 16 else 24
        put(length_at, len(text))
        text_at = length_at + 4
        r[text_at : text_at + len(text)] = text
    if checksum != _record_checksum(r):
        raise ValueError('Event checksum mismatch')
    put(size - 4, checksum)
    return bytes(r)


def _mail_attachment_count(tag, attr):
    """Decode the count shared by inline tails and normalized attachment rows."""
    return attr[2] if tag in 'ux' else int(tag in 'tv')


def _validate_record_length(kind, length, attr, event, body_size):
    """Check the fixed or compact frame before allocating the output buffer."""
    if kind == 1 and len(attr) == 64:
        compact = bool(struct.unpack_from('<I', attr)[0] & 0x80000000)
        expected = 144 + body_size if compact else 1168
    elif kind == 2 and 48 <= len(attr) <= 112:
        tag = chr(attr[0])
        attachments = _mail_attachment_count(tag, attr)
        if attachments > 16 or len(attr) != 48 + 4 * attachments:
            raise ValueError('Invalid mail attachment layout')
        compact = tag in 'swrdctvagux'
        expected = 128 + body_size + 4 * attachments if compact else 1152
    elif kind == 3:
        compact = event == ord('d')
        if compact:
            expected = max(128, 116 + body_size)
        elif event == ord('D'):
            expected = 1152
        else:
            expected = 128
    else:
        raise ValueError('Invalid row format')
    if length != expected or (not compact and body_size > 1024):
        raise ValueError('Invalid record body length')


def _put_word(record, offset, value):
    """Write one little-endian word, including the low half of a wide timestamp."""
    struct.pack_into('<I', record, offset, value & 0xFFFFFFFF)


def _write_article(record, attr, *, ident, parent, created, title, body, login, board):
    """The article trailer moves with the body in a compact record."""
    if len(attr) != 64 or len(record) < 144 + len(body):
        raise ValueError('Invalid article attributes')
    base = len(record) - 44
    record[:16] = attr[:16]
    record[base - 4 :] = attr[16:]
    _put_word(record, 0, ident | (struct.unpack_from('<I', record)[0] & 0x80000000))
    _put_word(record, 4, parent)
    _put_word(record, 8, len(title))
    _put_word(record, 12, len(body))
    record[16 : 16 + len(title)] = title
    record[96 : 96 + len(body)] = body
    _put_word(record, base - 4, created)
    _put_word(record, base, created >> 32)
    record[base + 4 : base + 4 + len(login)] = login
    _put_word(record, base + 36, board)


def _write_mail(record, attr, *, ident, actor, sender, recipient, parent, created, title, body):
    """Keep the ordered attachment IDs and checksum at the end of the frame."""
    if not 48 <= len(attr) <= 112 or len(record) < 128 + len(body):
        raise ValueError('Invalid mail attributes')
    record[:44] = attr[:44]
    record[len(record) - (len(attr) - 44) :] = attr[44:]
    for at, num in (
        (8, ident),
        (12, actor),
        (16, sender),
        (20, recipient),
        (24, parent),
        (28, len(title)),
        (32, len(body)),
        (36, created),
        (40, created >> 32),
    ):
        _put_word(record, at, num)
    record[44 : 44 + len(title)] = title
    record[124 : 124 + len(body)] = body


def _write_member(record, attr, *, ident, event, title, body, login, salt, password):
    """Restore the event layout before overlaying any applicable credential fields."""
    if chr(event) in 'Dd':
        if len(attr) != 36 or len(record) < 116 + len(body):
            raise ValueError('Invalid draft attributes')
        record[:32] = attr[:32]
        record[-4:] = attr[32:]
        _put_word(record, 20, len(title))
        _put_word(record, 24, len(body))
        record[32 : 32 + len(title)] = title
        record[112 : 112 + len(body)] = body
    else:
        if len(attr) != 128:
            raise ValueError('Invalid member attributes')
        record[:128] = attr
    _put_word(record, 4, ident)
    if chr(event) in 'AJ':
        record[8 : 8 + len(login)] = login
    if chr(event) in 'AJPQ':
        if len(salt) != 16 or len(password) != 32:
            raise ValueError('Invalid credentials')
        record[40:56] = salt
        record[56:88] = password


def encode(kind, row):
    """Rebuild one structured row. The shared recipient column holds the board for articles."""
    (
        stream,
        offset,
        n,
        ident,
        parent,
        actor,
        to,
        created,
        title,
        body,
        login,
        salt,
        password,
        attr,
        event,
        sender,
    ) = row
    if not 128 <= n <= 262400:
        raise ValueError('Invalid row length')
    title, body, login = (
        x.encode('utf8') if isinstance(x, str) else x for x in (title, body, login)
    )
    if len(title) > 80 or len(body) > 262144 or len(login) > 32:
        raise ValueError('Invalid row fields')
    _validate_record_length(kind, n, attr, event, len(body))
    record = bytearray(n)
    if kind == 1:
        _write_article(
            record,
            attr,
            ident=ident,
            parent=parent,
            created=created,
            title=title,
            body=body,
            login=login,
            board=to,
        )
    elif kind == 2:
        _write_mail(
            record,
            attr,
            ident=ident,
            actor=actor,
            sender=sender,
            recipient=to,
            parent=parent,
            created=created,
            title=title,
            body=body,
        )
    else:
        _write_member(
            record,
            attr,
            ident=ident,
            event=event,
            title=title,
            body=body,
            login=login,
            salt=salt,
            password=password,
        )
    return bytes(record)


def _normalized_row(db, stream, offset, kind, row):
    """Validate schema-5 scalar fields before reconstructing attributes."""
    from normalized_fields import attributes

    if type(row[14]) is not int or not 0 <= row[14] <= 255 or (kind == 1 and row[14] != 0):
        raise ValueError('Invalid normalized event')
    if row[13] != b'':
        raise ValueError('Duplicated normalized attributes')
    for i in (3, 4, 5, 6, 15):
        if type(row[i]) is not int or not 0 <= row[i] <= 0xFFFFFFFF:
            raise ValueError('Invalid normalized identity')
    if type(row[7]) is not int or not 0 <= row[7] <= 0x7FFFFFFFFFFFFFFF:
        raise ValueError('Invalid normalized timestamp')
    return (*row[:13], attributes(db, stream, offset, kind, row[14]), *row[14:])


def _mail_with_attachments(db, stream, row):
    """Reinsert ordered file IDs immediately before the trailing checksum."""
    attr = row[13]
    if len(attr) != 48:
        raise ValueError('Invalid normalized mail header')
    count = _mail_attachment_count(chr(attr[0]), attr)
    if count > 16:
        raise ValueError('Invalid attachment count')
    attachments = list(
        db.execute(
            'SELECT ordinal,file_id FROM mail_attachments WHERE stream=? AND offset=? ORDER BY ordinal',
            (stream, row[1]),
        )
    )
    if len(attachments) != count or any(
        i != ordinal or not 1 <= file <= 2147483647 for i, (ordinal, file) in enumerate(attachments)
    ):
        raise ValueError('Invalid attachment relationship')
    attr = attr[:44] + b''.join(struct.pack('<I', file) for _, file in attachments) + attr[44:]
    return (*row[:13], attr, *row[14:])


def _export_record(db, stream, kind, version, offset, row):
    if version >= 5:
        row = _normalized_row(db, stream, offset, kind, row)
    if kind == 2 and version >= 4:
        row = _mail_with_attachments(db, stream, row)
    encoded = encode(kind, row)
    if version >= 5 and _record_checksum(encoded) != int.from_bytes(encoded[-4:], 'little'):
        raise ValueError('Normalized record checksum mismatch')
    return encoded


def _write_rows(out, rows, length, *, offset_column, missing, truncated, encode_row):
    """Check continuity before encoding each row, including the first after the magic."""
    offset = 8
    # A traceback can keep the cursor alive while import removes its temporary DB.
    with closing(rows):
        for row in rows:
            if row[offset_column] != offset:
                raise ValueError(missing)
            data = encode_row(offset, row)
            out.write(data)
            offset += len(data)
    if offset != length:
        raise ValueError(truncated)


def export(db, stream, kind, magic, length, out):
    out.write(magic)
    if kind == 17:
        rows = db.execute(
            'SELECT offset,event_type,file_id,size,created_at,sha256,name,description,publisher,category,actor,text,checksum FROM vault_records WHERE stream=? ORDER BY offset',
            (stream,),
        )
        return _write_rows(
            out,
            rows,
            length,
            offset_column=0,
            missing='Missing vault record',
            truncated='Truncated vault stream',
            encode_row=lambda _, row: vault_encode(row[1:]),
        )
    if kind >= 4:
        rows = db.execute(
            'SELECT stream,offset,event_type,sequence,actor_id,target_id,created_at,CAST(text AS BLOB),checksum,flags,context_id FROM '
            + TABLES[kind]
            + ' WHERE stream=? ORDER BY offset',
            (stream,),
        )
        return _write_rows(
            out,
            rows,
            length,
            offset_column=1,
            missing='Missing event row',
            truncated='Truncated event stream',
            encode_row=lambda _, row: event_encode(kind, row),
        )
    version = db.execute('SELECT version FROM storage_meta WHERE id=1').fetchone()[0]
    rows = db.execute(
        'SELECT stream,offset,length,record_id,parent_id,actor_id,recipient_id,created_at,CAST(title AS BLOB),CAST(body AS BLOB),CAST(login AS BLOB),salt,password_hash,attributes,event_type,sender_id FROM '
        + TABLES[kind]
        + ' WHERE stream=? ORDER BY offset',
        (stream,),
    )
    return _write_rows(
        out,
        rows,
        length,
        offset_column=1,
        missing='Missing structured record',
        truncated='Truncated structured stream',
        encode_row=lambda offset, row: _export_record(db, stream, kind, version, offset, row),
    )
