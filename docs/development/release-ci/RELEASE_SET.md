# Cross-OS release-candidate gate

This gate **does not deploy anything**. It checks that prebuilt FreeBSD
15, Rocky Linux 10, and Debian 13 artifacts originate from the same
trusted main commit SHA and same base version. Each artifact directory
must have RELEASE-MANIFEST.json, SHA256SUMS, BUILD-INFO.txt and exact
listed binary packages.

The verifier checks required package counts and architectures,
SHA-256 hashes, redundant checksums, build source SHA and base versions.
It rejects wrong source revisions, corrupted/missing packages and
unsafe paths. The manifests are not signed: the operator still must
authenticate each source GitHub Actions run, and successful packaging
alone does not verify data upgrade or application behavior.

Usage after downloading verified workflow artifacts:

    python3 scripts/verify_release_set.py \
      --root /path/to/extracted/candidates \
      --source-sha FULL_MAIN_COMMIT_SHA \
      --output /path/to/new/RELEASE-SET.json

Directory layout:

    candidates/freebsd15/{liner-notes*.pkg, RELEASE-MANIFEST.json, SHA256SUMS, BUILD-INFO.txt}
    candidates/rocky10/{liner-notes*.rpm, RELEASE-MANIFEST.json, SHA256SUMS, BUILD-INFO.txt}
    candidates/debian13/{liner-notes*.deb, RELEASE-MANIFEST.json, SHA256SUMS, BUILD-INFO.txt}

The GitHub workflow "Release Set Verification" triggers only when the
trusted main-push **FreeBSD 15 Package CI** succeeds (or through manual
workflow dispatch for current main HEAD). Its trigger is deliberately after
FreeBSD packaging because the single local self-hosted runner may first
execute a lengthy Multi-OS Native CI suite. This avoids beginning a
short-lived release verification while FreeBSD packaging is still queued.
The verifier waits for any unfinished Rocky/Debian package jobs with a
strict timeout, rejects missing/failed runs and checks the same SHA.
It downloads
candidates from separate successful *main push* runs for the exact
main HEAD, validates them, and publishes RELEASE-SET.json plus authenticated-source-run references
(RELEASE-SOURCES.txt) as Actions artifacts. No deployment credentials are loaded.

Before turning on CD, test real package upgrades and rollbacks, database
and BBS link protocol compatibility, and confirm the live hosts' OS and
current installations read-only. The FreeBSD production host may not
have Apache, SofChat or its OS restarted.

## OS別候補の再取得

FreeBSD 15、Rocky Linux 10、Debian 13の候補取得はそれぞれ独立したJobで実行します。失敗時は該当する取得Jobを再実行でき、同じRelease Set実行内で他OSの取得済み候補を利用できます。最終検証は各候補のソースSHA、元のCI実行IDと試行番号を確認してから、従来のマニフェスト・パッケージ照合を実施します。候補の元のCIが再実行された場合は、そのOSの候補を取り直します。
