# CI provenance and fleet reconstruction

Status: design in progress; none of the proposed reuse mechanisms are enabled by this document.

## Profiles and inventory

- PR: FreeBSD 15, Debian 13, Rocky Linux and Solaris, on isolated hosted runners or containers; do not execute PR code on the home network.
- Ordinary main merge: those four plus FreeBSD 14 i386, Debian 12 i386 and openSUSE i386. Independent evidence must state the source revision used for each platform; a prior revision may only be reused after the checks below.
- Numbered release: all CI guests, with every release candidate and acceptance receipt tied to the same release commit. No fallback to an older revision. CI verification does not publish a tag or release.
- Fleet targets: FreeBSD 15 (.50), Rocky (.51), Solaris (.52), Ubuntu 26.10 (.53), Debian 13 (.59), Debian 12 (.61), NetBSD 11 (.63), FreeBSD 14 (.64), FreeBSD 14 i386 (.65), Debian 12 i386 (.66), NetBSD 11 i386 (.67), openSUSE i386 (.68), Ubuntu 22.04 (.69), Ubuntu 24.04 (.70), Ubuntu 26.04 (.71), OpenBSD 8 (.72), and OpenBSD 8 i386 (.73). Ubuntu 26.10 is the existing .53 guest, not another target.
- The current release matrix contains 12 targets. Five additions are not yet commissioned. OpenBSD i386 is on VMware; verify its inventory, ownership, admission and shutdown behavior rather than assuming Hyper-V semantics. A target that is missing or not commissioned must make the full release gate fail or be explicitly unavailable; it must never be counted as a pass.
- AlmaLinux is excluded from active CI jobs, fleet and new Release Sets. Preserve historical records as historical evidence; separately fix current user-facing support claims if needed.

## Revision and reuse contract

A reusable platform record must retain its actual build/test source SHA, separate from the current evaluation SHA. A merge gate may accept an older successful record only if the source commit is an ancestor of the evaluated trusted main, immutable artifact bytes match their recorded SHA-256, the producing workflow/run/attempt and platform match, and a versioned complete build-and-test input fingerprint agrees. Fingerprints must cover all source, generated content, scripts, build dependencies, compiler/runtime, target OS/ABI, relevant configuration, test definitions and external inputs. Inputs that cannot be identified or compared force a fresh build and test. A stale pass is not a test of the new SHA; receipts must say reused and identify its original provenance. Never rewrite the original package manifest or claim it was built at the new SHA.

Release mode requires the source SHA of every package and required OS test to equal the release commit, regardless of input equality. The existing deployment receipt is an exact-SHA contract and must not be populated with mixed-revision results. Any new merge receipt has a separate schema and consumer. The release verifier remains fail-closed, including version and package digest checks.

## Incremental planning and Release Set

Define a versioned dependency map per component and OS. Unknown paths, file modes, dynamic dependencies, missing history, changed toolchains, unpinned network inputs, and unrecognized policy versions invalidate reuse. Derive the plan from the whole change range, not only the last commit or a truncated API list. Keep OS and meaningful functional test evidence in separate immutable artifacts; do not count skipped tests as passed.

A merge Release Set may reuse independently verified candidates at different source revisions and must report every component revision and digest. A numbered release builds or reuses only candidates already built and tested at its exact commit. Rebuild only invalidated components, then assemble a fresh set manifest containing both reused and rebuilt provenance. Update every producer, collector, verification and deployment interface together; do not relax existing exact-SHA validators in isolation.

## Verification and rollout

Use local fixtures and isolated hosted runners to exercise input changes, unknown files, missing history, tampered artifacts, wrong platform, mismatched toolchain, stale and non-ancestor commits, malicious provenance, same-input mixed revisions, and mandatory exact-SHA rejection for numbered releases. Commission each additional guest using independently verified host keys, dedicated limited CI credentials, accurate OS/ABI checks, lease ownership and graceful shutdown. Validate actual 4-VM overlap and cleanup. Only trusted main runs on home hosts. Preserve archived evidence and backups.

## Findings from the current build inputs

The FreeBSD package workflow archives the full tracked repository and the generated manual. Debian and Rocky package workflows mount the checkout and use mutable image tags (`debian:trixie` and `rockylinux:10`), and install dependencies at runtime. Therefore a rule that hashes only an apparently OS-specific directory would not describe the inputs actually supplied to the current builds. The prototype fingerprint deliberately covers the entire tracked tree; it can demonstrate equivalent trees across distinct commits but cannot yet skip tests for a change to one OS. Real impact-based reuse requires audited scoped source archives or equivalent dependency tracing, immutable image digests, recorded dependency versions and toolchains, and tests proving that omitted inputs cannot affect each component. Unavailable or drifting inputs require a rebuild.
