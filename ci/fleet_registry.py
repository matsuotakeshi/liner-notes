"""The requested release fleet; provisioning remains a separate safety check."""

# Canonical CI target names, not a list discovered from a running host. A
# missing registered guest must block the numbered release rather than silently
# shrink its matrix. Ubuntu 26.10 is the existing `ubuntu` target.
RELEASE_TARGETS = frozenset({
    'freebsd', 'rocky', 'solaris', 'ubuntu', 'debian13', 'debian12',
    'netbsd', 'freebsd14', 'freebsd14-i386', 'debian12-i386',
    'netbsd11-i386', 'opensuse-i586', 'ubuntu22', 'ubuntu24', 'ubuntu26',
    'openbsd8', 'openbsd8-i386',
})


def require_complete_release_targets(targets):
    actual = set(targets)
    missing, extra = RELEASE_TARGETS - actual, actual - RELEASE_TARGETS
    if missing or extra:
        raise ValueError('Release fleet mismatch; missing=' + ','.join(sorted(missing)) +
                         '; unexpected=' + ','.join(sorted(extra)))
