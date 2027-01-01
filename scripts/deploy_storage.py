"""Disk budgets and retention for a root-private deployment state directory."""

import datetime
import gzip
import hashlib
import os
from pathlib import Path
import re
import shutil
import stat
import tempfile

from deploy_policy import HEX64, require

MIB = 1024**2
IDENTITY = re.compile(r'[1-9][0-9]*-[0-9a-f]{40}')


class StorageError(ValueError):
    """A closed, reportable space or quota rejection."""


def tree_budget(path):
    """Budget logical bytes, including sparse files, allocation and tar metadata."""
    info = path.lstat()
    if stat.S_ISDIR(info.st_mode):
        return 4096 + sum(tree_budget(child) for child in path.iterdir())
    if stat.S_ISREG(info.st_mode):
        return 4096 + ((info.st_size + 4095) // 4096) * 4096
    # A live service socket may disappear when its service stops.
    return 4096


def require_space(needs, reserve):
    """Add simultaneous requirements for paths on the same filesystem."""
    devices = {}
    for path, size in needs:
        device = path.stat().st_dev
        available = shutil.disk_usage(path).free
        free, total = devices.get(device, (available, 0))
        devices[device] = min(free, available), total + size
    if any(free < size + reserve for free, size in devices.values()):
        raise StorageError('Insufficient disk space for deployment and isolated restore')


def _compress_command_log(log, pending):
    with (
        log.open('rb') as source,
        gzip.GzipFile(filename='', mode='wb', fileobj=pending, mtime=0) as output,
    ):
        shutil.copyfileobj(source, output)
    pending.flush()
    os.fsync(pending.fileno())
    with log.open('rb') as source:
        return hashlib.file_digest(source, 'sha256').hexdigest()


def _verify_compressed_log(saved, checksum):
    info = saved.lstat()
    require(
        stat.S_ISREG(info.st_mode) and info.st_uid == os.geteuid() and not info.st_mode & 0o077,
        'Unsafe compressed deployment evidence',
    )
    with gzip.open(saved, 'rb') as compressed:
        require(
            hashlib.file_digest(compressed, 'sha256').hexdigest() == checksum,
            'Compressed deployment evidence did not verify',
        )


def _log_fingerprint(info):
    return info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns


class DeploymentStorage:
    def __init__(self, root, profile):
        self.root = root
        self.target = profile['target']
        self.profile = profile
        config = profile.get('backup_retention', {})
        require(
            isinstance(config, dict)
            and set(config) <= {'keep_generations', 'max_bytes', 'reserve_bytes'},
            'Invalid deployment backup retention settings',
        )
        self.keep = config.get('keep_generations', 2)
        self.limit = config.get('max_bytes')
        self.reserve = config.get('reserve_bytes', 128 * MIB)
        require(
            type(self.keep) is int and self.keep >= 1, 'At least one backup generation is required'
        )
        require(
            'max_bytes' not in config or (type(self.limit) is int and self.limit > 0),
            'Backup max_bytes must be a positive integer',
        )
        require(
            type(self.reserve) is int and self.reserve >= 0,
            'Backup reserve_bytes must be a nonnegative integer',
        )

    def artifacts(self, identity, suffix):
        require(IDENTITY.fullmatch(identity), 'Invalid storage transaction identity')
        return self.root / (identity + suffix)

    def archive_path(self, identity, state):
        path = self.artifacts(identity, '.tar')
        filename = state.get('backup_archive', path.name)
        require(
            filename in (path.name, path.name + '.gz'), 'Unexpected deployment archive filename'
        )
        return self.root / filename

    def regular_archive(self, path):
        info = path.lstat()
        require(
            stat.S_ISREG(info.st_mode)
            and info.st_uid == os.geteuid()
            and stat.S_IMODE(info.st_mode) == 0o600
            and info.st_nlink == 1,
            'Unsafe deployment backup archive',
        )
        return info.st_size

    def remove_scratch(self, identity, suffix):
        path = self.artifacts(identity, suffix)
        try:
            info = path.lstat()
        except FileNotFoundError:
            return
        require(
            stat.S_ISDIR(info.st_mode)
            and info.st_uid == os.geteuid()
            and not info.st_mode & 0o077
            and info.st_dev == self.root.stat().st_dev
            and not os.path.ismount(path),
            'Unsafe deployment work directory',
        )
        require(
            shutil.rmtree.avoids_symlink_attacks,
            'Safe deployment work-directory removal is unavailable',
        )
        # Never descend into another mounted filesystem within a restore tree.
        for folder, dirs, _ in os.walk(path, followlinks=False):
            for name in dirs:
                child = Path(folder) / name
                if not child.is_symlink():
                    require(
                        child.stat().st_dev == info.st_dev and not os.path.ismount(child),
                        'Mounted filesystem in deployment work directory',
                    )
        shutil.rmtree(path)

    def reconcile(self, records):
        """Reclaim only derivatives of a healthy, verified transaction."""
        for identity, state in records.items():
            if not self.verified(identity, state):
                continue
            self.remove_scratch(identity, '-packages')
            self.remove_scratch(identity, '-restore')
            archive = self.archive_path(identity, state)
            if state['backup_storage'] == 'off-host' and os.path.lexists(archive):
                self.regular_archive(archive)
                archive.unlink()

    def compress_evidence(self):
        """Rotate the private command log once all host operations have completed."""
        log = self.root / 'commands.log'
        if not os.path.lexists(log):
            return
        original = log.lstat()
        require(
            stat.S_ISREG(original.st_mode)
            and original.st_uid == os.geteuid()
            and original.st_nlink == 1
            and not original.st_mode & 0o077,
            'Unsafe deployment command log',
        )
        if not original.st_size:
            return

        history = self.root / 'archived'
        history.mkdir(mode=0o700, exist_ok=True)
        info = history.lstat()
        require(
            stat.S_ISDIR(info.st_mode) and info.st_uid == os.geteuid() and not info.st_mode & 0o077,
            'Unsafe deployment archive history',
        )
        with tempfile.NamedTemporaryFile(prefix='.commands-', dir=history) as pending:
            checksum = _compress_command_log(log, pending)
            dest = history / f'commands-{checksum}.jsonl.gz'
            saved = dest if os.path.lexists(dest) else Path(pending.name)
            _verify_compressed_log(saved, checksum)
            if saved != dest:
                os.link(pending.name, dest)
            fd = os.open(history, os.O_RDONLY | os.O_DIRECTORY)
            try:
                os.fsync(fd)
            finally:
                os.close(fd)

        require(
            _log_fingerprint(log.lstat()) == _log_fingerprint(original),
            'Deployment log changed during rotation',
        )
        log.unlink()

    def verified(self, identity, state):
        return (
            IDENTITY.fullmatch(identity)
            and state.get('target') == self.target
            and identity.endswith('-' + state.get('source_sha', ''))
            and state.get('result') == 'healthy'
            and state.get('backup_storage') in ('local', 'off-host')
            and state.get('backup_id') == self.target + '-' + identity
            and isinstance(state.get('backup_sha256'), str)
            and HEX64.fullmatch(state['backup_sha256'])
        )

    def archives(self):
        """Include failed/orphaned backups and operator archives in the quota."""

        def is_archive(path):
            return any(
                path.name.endswith(ext) and IDENTITY.fullmatch(path.name[: -len(ext)])
                for ext in ('.tar', '.tar.gz')
            )

        def walk(directory):
            for path in directory.iterdir():
                info = path.lstat()
                if stat.S_ISDIR(info.st_mode) and not path.name.endswith(('-restore', '-packages')):
                    yield from walk(path)
                elif is_archive(path):
                    yield path, self.regular_archive(path)

        for path in self.root.iterdir():
            if is_archive(path):
                yield path, self.regular_archive(path)
        history = self.root / 'archived'
        if os.path.lexists(history):
            require(stat.S_ISDIR(history.lstat().st_mode), 'Unsafe deployment archive history')
            yield from walk(history)

    def archive_budget(self, roots):
        return 64 * MIB + sum(tree_budget(Path(path)) for path in roots)

    def prune(self, records, incoming=0):
        """Plan rotation before deleting anything. Keep the newest prior fallback."""
        archives = dict(self.archives())
        managed = []
        for identity, state in records.items():
            if self.verified(identity, state) and state['backup_storage'] == 'local':
                path = self.archive_path(identity, state)
                if path in archives:
                    when = datetime.datetime.fromisoformat(state['finished_at'])
                    require(when.tzinfo is not None, 'Backup audit timestamp has no timezone')
                    managed.append((when, path))
        newest_first = [p for _, p in sorted(managed, reverse=True)]
        # Even with keep_generations=1, an existing newest backup survives until
        # the new generation and successful deployment have both been verified.
        victims = newest_first[self.keep :]
        remaining = sum(archives.values()) + incoming - sum(archives[p] for p in victims)
        if self.limit is not None:
            for path in reversed(newest_first[1 : self.keep]):
                if remaining <= self.limit:
                    break
                victims.append(path)
                remaining -= archives[path]
            if remaining > self.limit:
                raise StorageError(
                    'Backup capacity limit cannot accommodate the verified fallback and deployment'
                )
        for path in victims:
            self.regular_archive(path)
            path.unlink()

    def budget(self, archive_bytes, package_bytes=0, *, staged=False):
        app = tree_budget(Path(self.profile['restore_application']['data_root']))
        # Database snapshots are sequential. Budget the largest configured DB and
        # its rollback/WAL side files on the filesystem used by tempfile.
        check_bytes = max(
            (
                sum(
                    tree_budget(p)
                    for p in (
                        Path(item['path']),
                        Path(item['path'] + '-wal'),
                        Path(item['path'] + '-journal'),
                    )
                    if p.exists()
                )
                for item in self.profile['database_checks']
            ),
            default=0,
        )
        needs = [
            (self.root, 2 * archive_bytes + (0 if staged else package_bytes)),
            (Path('/var/tmp'), app),
            (Path(tempfile.gettempdir()), 2 * check_bytes + 16 * MIB),
            (Path('/usr/local' if self.target == 'srv.ysni.org' else '/usr'), package_bytes),
            (Path('/var'), package_bytes),
        ]
        require_space(needs, self.reserve)
        if (
            self.limit is not None
            and sum(size for _, size in self.archives()) + archive_bytes > self.limit
        ):
            raise StorageError('Backup capacity limit exceeded before archive creation')
        return archive_bytes
