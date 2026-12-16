"""Scope only changes with an isolated platform dependency."""

DOMAINS = {
    'debian': (
        'debian/',
        'linux/deb/',
        'linux/apparmor/',
        'ci/test-debian-package-upgrade.sh',
        '.github/workflows/debian-package.yml',
    ),
    'rocky': (
        'linux/rpm/liner-notes.spec',
        'linux/selinux/',
        'ci/test-rocky-package-upgrade.sh',
        '.github/workflows/rocky-package.yml',
    ),
    'freebsd': ('ports/comms/liner-notes/',),
    'solaris': ('solaris/',),
    'opensuse': ('linux/rpm/liner-notes-suse.spec',),
}

TARGETS = {
    'debian': ('debian13', 'debian12-i386'),
    'rocky': ('rocky',),
    'freebsd': ('freebsd', 'freebsd14-i386'),
    'solaris': ('solaris',),
    'opensuse': ('opensuse-i586',),
}

PACKAGE_PEER = {'debian13': 'rocky', 'rocky10': 'debian'}


def in_domain(path, domain):
    return any(
        path.startswith(rule) if rule.endswith('/') else path == rule for rule in DOMAINS[domain]
    )


def change_domain(paths):
    for domain in DOMAINS:
        if paths and all(in_domain(path, domain) for path in paths):
            return domain
    return 'full'
