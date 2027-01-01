"""State-directory acceptance in the offline FreeBSD package upgrade jail."""

import os
from pathlib import Path
import pwd
import stat
import sys

from freebsd_jail_samples import check_other_owners, validate_retained_tree


# Account and group allocations in the private Port. Refuse foreign fixture IDs.
ACCOUNTS = {
    'liner_notes': (64964, 'liner_notes'),
    'liner_notes_web': (64965, 'liner_notes_web'),
    'liner_notes_link': (64966, 'liner_notes_linkctl'),
}
HOMES = {'/var/db/liner-notes': 'liner_notes', '/var/db/liner-notes-web': 'liner_notes_web'}
PRIVATE = {
    **HOMES,
    '/var/db/liner-notes/spool': 'liner_notes',
    '/var/db/liner-notes-web/spool': 'liner_notes_web',
    '/var/db/liner-notes-link': 'liner_notes_link',
    '/var/log/liner-notes': 'liner_notes',
}


def directory_info(path):
    """lstat each component before accessing a fixed jail directory."""
    for ancestor in reversed((path, *path.parents)):
        info = ancestor.lstat()
        if not stat.S_ISDIR(info.st_mode):
            raise ValueError(f'Expected an ordinary fixture directory: {ancestor}')
    return info


def private_state(command, directories, *, seed_operator=False):
    """The seed models an administrator protecting an old installation before upgrade."""
    prior_modes = {}
    for name, user in directories.items():
        path = Path(name)
        info = directory_info(path)
        owner = pwd.getpwnam(user)
        mode = stat.S_IMODE(info.st_mode)
        assert (info.st_uid, info.st_gid) == (owner.pw_uid, owner.pw_gid), (
            name,
            info.st_uid,
            info.st_gid,
            mode,
        )
        prior_modes[name] = f'{mode:04o}'
        if seed_operator and mode == 0o755 and name in HOMES:
            path.chmod(0o700)
            info = path.lstat()
        assert stat.S_IMODE(info.st_mode) == 0o700, (name, oct(info.st_mode))
        command(['/bin/test', '-x', name], user=owner)
    # A foreign service must receive EACCES from the kernel, including any ACL.
    check = (
        "import os,sys\nfor name in sys.argv[1:]:\n"
        " try: os.chdir(name)\n except PermissionError: continue\n"
        " raise SystemExit('Foreign service entered '+name)"
    )
    for other in set(directories.values()):
        command(
            [
                sys.executable,
                '-I',
                '-c',
                check,
                *(name for name, owner in directories.items() if owner != other),
            ],
            user=pwd.getpwnam(other),
        )
    return prior_modes


def require_stopped(command, uids):
    processes = command(
        ['/bin/ps', '-ax', '-o', 'uid=', '-o', 'ruid=', '-o', 'svuid=']
    ).splitlines()
    assert processes and all(
        len(line.split()) == 3 and not uids.intersection(map(int, line.split()))
        for line in processes
    ), 'A fixture service still has a live process'


def _fixture_accounts(grp):
    """Verify the fixed account mapping and exclude foreign group members before removal."""
    accounts = {}
    for name, (uid, group) in ACCOUNTS.items():
        account = pwd.getpwnam(name)
        assert (account.pw_uid, account.pw_gid, account.pw_shell) == (uid, uid, '/usr/sbin/nologin')
        assert pwd.getpwuid(uid).pw_name == name and grp.getgrgid(uid).gr_name == group
        assert set(grp.getgrnam(group).gr_mem) <= ACCOUNTS.keys()
        accounts[name] = uid
    assert all(
        user.pw_gid not in accounts.values() or user.pw_name in accounts for user in pwd.getpwall()
    )
    return accounts


def _fixture_paths():
    """Check every parent and any existing tree before starting pkg delete."""
    paths = (
        *HOMES,
        '/var/db/liner-notes-link',
        '/var/log/liner-notes',
        '/usr/local/etc/liner-notes',
        '/usr/local/share/liner-notes',
    )
    for name in paths:
        path = Path(name)
        directory_info(path.parent)
        if os.path.lexists(path):
            directory_info(path)
    return paths


def _check_retained_paths(pkg, command, paths, edits, samples, directories):
    """Finish all ownership and content checks before moving even the first tree."""
    for field in ('%Fp', '%D'):
        check_other_owners(paths, command([pkg, 'query', '-a', field]).splitlines())
    if not all(os.path.lexists(name) for name in edits):
        raise ValueError('Operator file disappeared during package removal')
    for name in paths:
        path = Path(name)
        if os.path.lexists(path):
            directory_info(path)
            if name.startswith('/usr/local/'):
                validate_retained_tree(path, edits, samples, directories)


def _check_reinstallation(pkg, command, version, inventory, grp):
    """Require the intended package and fresh service accounts before checking DAC."""
    assert command([pkg, 'query', '%v %o', 'liner-notes']) == version + ' comms/liner-notes'
    assert sorted(command([pkg, 'query', '%n']).splitlines()) == sorted([*inventory, 'liner-notes'])
    for name, (uid, group) in ACCOUNTS.items():
        account = pwd.getpwnam(name)
        assert (account.pw_uid, account.pw_gid, account.pw_dir) == (uid, uid, '/nonexistent')
        assert grp.getgrgid(uid).gr_name == group


def fresh_install(pkg, candidate, version, command, install_argv, edits, samples, directories):
    """Only after old-package recovery: remove the isolated fixture and test fresh defaults."""
    import grp

    assert os.geteuid() == 0 and sys.platform.startswith('freebsd')
    assert command(['/sbin/sysctl', '-n', 'security.jail.jailed']) == '1'
    assert command(['/bin/hostname']) == 'liner-ci.invalid'
    assert Path(__file__).resolve() == Path('/ci/source/ci/freebsd_jail_state.py')
    accounts = _fixture_accounts(grp)
    uids = set(accounts.values())
    require_stopped(command, uids)
    paths = _fixture_paths()
    saved = Path('/ci/fresh-install-retained')
    assert directory_info(saved.parent).st_uid == 0
    saved.mkdir(mode=0o700)
    command([pkg, 'delete', '-y', 'liner-notes'])
    inventory = command([pkg, 'query', '%n']).splitlines()
    assert 'liner-notes' not in inventory
    _check_retained_paths(pkg, command, paths, edits, samples, directories)
    for name in paths:
        path = Path(name)
        if os.path.lexists(path):
            path.rename(saved / name.lstrip('/').replace('/', '-'))
        assert not os.path.lexists(path)
    for name, (uid, group) in ACCOUNTS.items():
        # FreeBSD pw may remove an empty matching primary group with its user.
        try:
            account = pwd.getpwnam(name)
        except KeyError:
            pass
        else:
            assert (account.pw_uid, account.pw_gid) == (uid, uid)
            command(['/usr/sbin/pw', 'userdel', name])  # never remove home contents
        try:
            fixed = grp.getgrnam(group)
        except KeyError:
            pass
        else:
            assert fixed.gr_gid == uid and not fixed.gr_mem
            command(['/usr/sbin/pw', 'groupdel', group])
    assert set(accounts).isdisjoint(user.pw_name for user in pwd.getpwall())
    assert uids.isdisjoint(user.pw_uid for user in pwd.getpwall())
    assert uids.isdisjoint(group.gr_gid for group in grp.getgrall())
    command(install_argv([pkg, 'add', candidate]))
    _check_reinstallation(pkg, command, version, inventory, grp)
    # No rc service or administrator setup has run since installing this candidate.
    require_stopped(command, uids)
    return private_state(command, PRIVATE)
