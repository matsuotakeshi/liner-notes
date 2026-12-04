# Optional CI VM coordination: manual source review

The CI adapter adds optional per-target coordination around the existing
native CI operation. Without `CI_VM_TARGETS`, execution follows the existing
path; the initial coordinator only admits FreeBSD. The direct FreeBSD package
workflow acquires the same lease before its remote operations. Its trusted
supervisor continues to require committed sources and now checks the adapter
as well. The lint workflow adds tests for this adapter and its wrappers.

Reviewed the Solaris installation manual's CI scope, exact-source and
dependency descriptions, and the FreeBSD installation manual against these
changes. The adapter does not change the documented build, package, account,
or operating-system installation steps. `CI_CD.md` records the optional
coordinator, failure behavior, and existing host-key and worker-lock checks.
The five affected source-lock entries record that review; the remaining
entries and published installation instructions are unchanged. This review is
not evidence that automatic VM management has been deployed or validated.
