"""Rocky CI mirror failures, without changing the host or contacting repositories."""

from contextlib import redirect_stderr
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / "ci"))
import rocky_mirrors


def missing(repo):
    return (
        f"Error: Failed to download metadata for repo '{repo}': "
        "Cannot prepare internal mirrorlist: No URLs in mirrorlist\n"
    )


class RockyMirrorTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.repo = self.root / "rocky.repo"
        self.base = "mirrorlist=https://mirrors.rockylinux.org/mirrorlist?repo=BaseOS-$releasever"
        self.stream = self.base.replace("BaseOS", "AppStream")
        self.original = (
            f"[baseos]\n{self.base}\n#baseurl=http://unused\ngpgcheck=1\n"
            "gpgkey=file:///etc/pki/rpm-gpg/RPM-GPG-KEY-Rocky-10\nsslverify=1\n"
            f"[appstream]\n{self.stream}\nenabled=1\n"
            f"[baseos-source]\n{self.base}\nenabled=0\n"
        )
        self.repo.write_bytes(self.original.encode())

    def simulate(self, *answers):
        results = [subprocess.CompletedProcess([], code, out) for code, out in answers]
        with (
            patch.object(subprocess, "run", side_effect=results) as run,
            redirect_stderr(io.StringIO()),
        ):
            result = rocky_mirrors.prepare(self.root)
        self.assertEqual(run.call_count, len(answers))
        for call in run.call_args_list:
            self.assertEqual(call.args[0], ["dnf", "makecache"])
            self.assertEqual(call.kwargs["env"]["LC_ALL"], "C")
        return result

    def test_success_never_edits_settings(self):
        self.assertEqual(self.simulate((0, "cache ready")), 0)
        self.assertEqual(self.repo.read_bytes(), self.original.encode())

    def test_only_failed_sections_change_and_checks_survive(self):
        self.assertEqual(
            self.simulate((1, missing("baseos")), (1, missing("appstream")), (0, "")), 0
        )
        direct = "baseurl=https://dl.rockylinux.org/pub/rocky/10/BaseOS/$basearch/os/"
        expected = self.original.replace(self.base, direct, 1).replace(
            self.stream, direct.replace("BaseOS", "AppStream")
        )
        self.assertEqual(self.repo.read_text(encoding="utf-8"), expected)

    def test_extras_and_crb_recover_independently(self):
        path = self.root / "rocky-extras.repo"
        path.write_text(f"[extras]\n{self.base}\n[crb]\n{self.stream}\n", encoding="utf-8")
        error = missing("extras").replace("No URLs in mirrorlist", "Curl error (28): timeout")
        self.assertEqual(self.simulate((1, error), (1, missing("crb")), (0, "")), 0)
        settings = path.read_text(encoding="utf-8")
        self.assertIn("/rocky/10/extras/$basearch/os/", settings)
        self.assertIn("/rocky/10/CRB/$basearch/os/", settings)
        self.assertEqual(self.repo.read_bytes(), self.original.encode())

    def test_direct_download_failure_is_fatal(self):
        self.assertEqual(self.simulate((1, missing("baseos")), (3, "Bad checksum")), 3)

    def test_unrelated_errors_propagate_without_edit(self):
        for error in (
            missing("epel"),
            "Error: GPG check FAILED",
            "Error: Failed to download metadata for repo 'baseos': Bad checksum",
            "Error: Failed to download metadata for repo 'baseos': All mirrors were tried",
        ):
            with self.subTest(error=error):
                self.assertEqual(self.simulate((5, error)), 5)
                self.assertEqual(self.repo.read_bytes(), self.original.encode())

    def test_no_retry_loop_or_silent_success(self):
        self.assertEqual(self.simulate((1, missing("baseos")), (7, missing("baseos"))), 7)

    def test_refuse_other_hosts_and_ambiguous_definitions(self):
        for content in (
            self.original.replace("mirrors.rockylinux.org", "example.invalid"),
            self.original * 2,
        ):
            with self.subTest(content=content):
                self.repo.write_bytes(content.encode())
                with self.assertRaisesRegex(RuntimeError, "one official mirrorlist"):
                    self.simulate((1, missing("baseos")))
                self.assertEqual(self.repo.read_bytes(), content.encode())

    def test_refuse_outside_ci(self):
        with patch.dict("os.environ", {}, clear=True), patch.object(subprocess, "run") as run:
            with self.assertRaisesRegex(SystemExit, "disposable"):
                rocky_mirrors.main()
            run.assert_not_called()


if __name__ == "__main__":
    unittest.main()
