#!/bin/bash
set -euo pipefail
cat /etc/os-release
dnf install -y clang gcc make openssl-devel sqlite-devel libssh-devel openssh-clients python3.11 python3.11-pip tar gzip procps-ng shadow-utils systemd telnet
# gconv plug-ins must match the glibc ABI selected by the build dependencies.
glibc_version=$(rpm -q --qf '%{VERSION}-%{RELEASE}.%{ARCH}' glibc)
dnf install -y "glibc-gconv-extra-${glibc_version}"
useradd --create-home bbstest
mkdir /home/bbstest/source
tar -C /source --exclude=.git --exclude=build -cf - . | tar -C /home/bbstest/source -xf -
chown -R bbstest:bbstest /home/bbstest/source
runuser -u bbstest -- bash -c '
  set -euo pipefail
  cd /home/bbstest/source
  export CC=clang
  unset SSH_CFLAGS SSH_LIBS  # Exercise the source defaults, including password login.
  export LINER_TEST_START_TIMEOUT=180
  make -j2 CC=clang PYTHON=python3.11 SQLITE_CFLAGS= SQLITE_LIBS=-lsqlite3
  python3.11 tests/test_linux_install.py
'
cd /home/bbstest/source
# Match the restrictive mask inherited from the FreeBSD jail helper.
(umask 077; python3.11 tests/test_door_broker_linux.py ./runtime)
python3.11 scripts/install-linux.py --python /usr/bin/python3.11
useradd --system --home-dir /var/lib/liner-notes --shell /sbin/nologin liner_notes
systemd-analyze verify /usr/local/lib/systemd/system/liner-notes.service
systemd-analyze verify /usr/local/share/liner-notes/door-services/*.service
/usr/local/bin/liner-notes-admin --help
/usr/local/bin/liner-notes-doctor --help
/usr/local/bin/liner-notes-check-resume --help
python3.11 tests/test_linux_service.py
runuser -u bbstest -- bash -c '
  set -euo pipefail
  cd /home/bbstest/source
  export CC=clang
  unset SSH_CFLAGS SSH_LIBS  # Exercise the source defaults, including password login.
  export LINER_TEST_START_TIMEOUT=180
  python3.11 -m venv .web-venv
  .web-venv/bin/pip install -r webui/requirements.txt -r link-requirements.txt -r tests/ssh-requirements.txt
  .web-venv/bin/python tests/test_ssh_sources.py
  .web-venv/bin/python tests/test_freebsd_door_rc.py
  export LINER_NOTES_REQUIRE_CHARSETS=1
  .web-venv/bin/python tests/test_ssh_transport.py ./runtime
  make PYTHON="$PWD/.web-venv/bin/python" test-doctor
  make CC=clang PYTHON="$PWD/.web-venv/bin/python" SQLITE_CFLAGS= SQLITE_LIBS=-lsqlite3 \
    test-stage73 test-stage74 test-stage74-scale
  archive_args=()
  if [ -f /source/build/lrzsz-source/lrzsz-0.13.1.tar.gz ]; then
    archive_args=(--archive /source/build/lrzsz-source/lrzsz-0.13.1.tar.gz)
  fi
  if ! python3.11 scripts/build-lrzsz.py /home/bbstest/lrzsz-check "${archive_args[@]}"; then
    if [ -f /home/bbstest/lrzsz-check/build.txt ]; then
      cat /home/bbstest/lrzsz-check/build.txt
    fi
    exit 1
  fi
  LINER_TEST_ZMODEM_SSH=1 make CC=clang PYTHON="$PWD/.web-venv/bin/python" SQLITE_CFLAGS= SQLITE_LIBS=-lsqlite3 \
    test-zmodem test-legacy-transfers test-stage64-zmodem test-stage65-zmodem test-stage67-mail-transfer \
    test-stage68-batch test-stage69-transfer test-stage71-receipt \
    LRZ=/home/bbstest/lrzsz-check/local/bin/lrz LSZ=/home/bbstest/lrzsz-check/local/bin/lsz
  .web-venv/bin/python tests/test_zmodem_soak.py /home/bbstest/lrzsz-check/local/bin/lrz /home/bbstest/lrzsz-check/local/bin/lsz
  # Match native Linux stack limits; Docker may inherit an unlimited stack.
  ulimit -s 8192
  make CC=clang PYTHON=python3.11 SQLITE_CFLAGS= SQLITE_LIBS=-lsqlite3 check test-stage67 test-stage68 test-stage69 test-stage70
  make CC=clang PYTHON="$PWD/.web-venv/bin/python" SQLITE_CFLAGS= SQLITE_LIBS=-lsqlite3 test-stage72
'
