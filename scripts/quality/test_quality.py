"""Small positive and negative fixtures for the v0.79 baseline gate."""

from contextlib import contextmanager
import io
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import audit
import check_behavior
import check_boundaries
from c_metrics import measure, new_parser
from formatting import measure_format
from scope import build_inputs, classify, inventory, source_kind


@contextmanager
def baseline_reports(tracked):
    """Isolate the gate from package versions, Git and previous quality artifacts."""
    with (
        tempfile.TemporaryDirectory() as tmp,
        patch.multiple(audit, HERE=Path(tmp), OUTPUT=Path(tmp)),
        patch("audit.dependencies"),
        patch("audit.reference", return_value={"fixed": b"source"}),
    ):
        root = Path(tmp)
        (root / "baseline").mkdir()
        audit.write_json_report(root / "baseline.json", {"tracked": 1})
        audit.write_json_report(root / "baseline/counts.json", {"tracked": tracked})
        yield root


@contextmanager
def controlled_pair():
    """Keep real seed files and comparison logic, without building or launching either BBS."""

    def seed(root, command, *, zone):
        target = command[-1]
        target.mkdir()
        (target / "fixture.bin").write_bytes(b"initial")

    with (
        tempfile.TemporaryDirectory() as folder,
        patch.object(check_behavior, "reference"),
        patch.object(check_behavior, "inventory"),
        patch.object(check_behavior, "build"),
        patch.object(check_behavior, "reject_numeric_mutation"),
        patch.object(check_behavior, "run", side_effect=seed) as run,
        patch.object(check_behavior, "observe", return_value={"sample": "same"}) as observe,
    ):
        yield Path(folder), run, observe


class RegistryProbeTests(unittest.TestCase):
    def setUp(self):
        tree = tempfile.TemporaryDirectory()
        self.addCleanup(tree.cleanup)
        self.root = Path(tree.name)
        src = self.root / "src"
        src.mkdir()
        self.ui = src / "session_ui.c"
        self.ssh = src / "session.c"
        self.messages = src / "display_resources.c"
        self.ui.write_bytes(b"session_ui_rtbbs()\r\n")
        self.ssh.write_bytes(b"OPENSSL_cleanse(q);\nOPENSSL_cleanse(line);\n")
        self.messages.write_bytes(b'"LANGUAGE_CHANGED",\r\n   "LANGUAGE_ERROR", "LANGUAGE_LIST"')
        self.original = self.snapshot()
        self.inventory = [sys.executable, "-B", "tests/display_menu_inventory.py", "--check"]
        self.sources = [sys.executable, "-B", "tests/test_ssh_sources.py", "SshSources"]

    def snapshot(self):
        return {path: path.read_bytes() for path in (self.ui, self.ssh, self.messages)}

    def test_registry_probes_change_one_file_at_a_time_and_restore_bytes(self):
        seen = []

        def run(command, *, cwd, check, timeout, capture_output=False):
            self.assertEqual((cwd, timeout), (self.root, 60))
            changes = self.snapshot().items() - self.original.items()
            seen.append((command, changes))
            self.assertEqual((check, capture_output), (not changes, bool(changes)))
            diagnostics = {
                self.ui: b"registered UI and packaged UI directories disagree",
                self.ssh: b"FAIL: test_authentication_uses_worker",
                self.messages: b"display message order differs",
            }
            stderr = b"".join(diagnostics[path] for path, _ in changes)
            return subprocess.CompletedProcess(command, int(bool(changes)), stderr=stderr)

        with patch("check_boundaries.subprocess.run", side_effect=run), patch("builtins.print"):
            check_boundaries.check_registries(self.root, self.ssh.name)
        swapped = b'"LANGUAGE_ERROR",\r\n   "LANGUAGE_CHANGED", "LANGUAGE_LIST"'
        self.assertEqual(
            seen,
            [
                (self.inventory, set()),
                (self.inventory, {(self.ui, b"session_ui_missing()\r\n")}),
                (self.sources, set()),
                (self.sources, {(self.ssh, b"missing_cleanse(q);\nmissing_cleanse(line);\n")}),
                (self.inventory, {(self.messages, swapped)}),
            ],
        )
        self.assertEqual(self.snapshot(), self.original)

    def test_failed_initial_inventory_stops_before_changes(self):
        failure = subprocess.CalledProcessError(1, self.inventory)
        with patch("check_boundaries.subprocess.run", side_effect=failure) as run:
            with self.assertRaises(subprocess.CalledProcessError):
                check_boundaries.check_registries(self.root, self.ssh.name)
        run.assert_called_once_with(self.inventory, cwd=self.root, check=True, timeout=60)
        self.assertEqual(self.snapshot(), self.original)


class NumericProbeTests(unittest.TestCase):
    """Only the expected assertion on a rejected value may satisfy this probe."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.source = self.root / "src/mmm_input.c"
        self.source.parent.mkdir()
        self.source.write_bytes(b"/* input */\r\nreturn end && !*end;\r\n")

    def test_compile_only_the_changed_copy_and_confirm_the_assertion(self):
        original = self.source.read_bytes()
        result = subprocess.CompletedProcess([], -signal.SIGABRT, stderr=b"value == cases[i].value")
        with (
            patch.object(check_behavior, "run") as compile_probe,
            patch.object(subprocess, "run", return_value=result) as execute,
            patch("sys.stdout", new_callable=io.StringIO) as output,
        ):
            check_behavior.reject_numeric_mutation(self.root)
        self.assertEqual(self.source.read_bytes(), original)
        self.assertEqual(
            (self.root / "changed.c").read_bytes(),
            b"/* input */\r\nif(end && *end){ *out=99; } return end && !*end;\r\n",
        )
        compile_probe.assert_called_once()
        directory, args = compile_probe.call_args.args
        self.assertEqual(directory, self.root)
        self.assertEqual(args.count("changed.c"), 1)
        self.assertIn("tests/test_mmm_numbers.c", args)
        self.assertNotIn("src/mmm_input.c", args)
        execute.assert_called_once_with(
            ["./numbers"], cwd=self.root, capture_output=True, timeout=10
        )
        self.assertEqual(output.getvalue(), "PASS altered numeric output rejected\n")

    def test_missing_or_ambiguous_result_stops_before_build(self):
        for copies in (0, 2):
            self.source.write_bytes(b"return end && !*end;\n" * copies)
            with self.subTest(copies=copies), patch.object(subprocess, "run") as run:
                with self.assertRaisesRegex(ValueError, "exactly one numeric result"):
                    check_behavior.reject_numeric_mutation(self.root)
                run.assert_not_called()
                self.assertFalse((self.root / "changed.c").exists())

    def test_unrelated_failures_cannot_prove_detection(self):
        expected = b"value == cases[i].value"
        cases = ((0, expected), (1, expected), (-signal.SIGABRT, b"other assertion"))
        for status, message in cases:
            result = subprocess.CompletedProcess([], status, stderr=message)
            with (
                self.subTest(status=status),
                patch.object(check_behavior, "run"),
                patch.object(subprocess, "run", return_value=result),
                patch("sys.stdout", new_callable=io.StringIO) as output,
            ):
                with self.assertRaisesRegex(AssertionError, "Missing rejection"):
                    check_behavior.reject_numeric_mutation(self.root)
                self.assertEqual(output.getvalue(), "")

    def test_build_failure_does_not_run_a_previous_binary(self):
        failure = subprocess.CalledProcessError(1, "clang")
        with (
            patch.object(check_behavior, "run", side_effect=failure),
            patch.object(subprocess, "run") as execute,
            self.assertRaises(subprocess.CalledProcessError),
        ):
            check_behavior.reject_numeric_mutation(self.root)
        execute.assert_not_called()


class BaselineTests(unittest.TestCase):
    def test_negative_probe_requires_a_real_change(self):
        with tempfile.TemporaryDirectory() as tmp, patch("check_boundaries.subprocess.run") as run:
            root = Path(tmp)
            path = root / "fixture.c"
            path.write_bytes(b"unchanged")
            with self.assertRaisesRegex(AssertionError, "No change"):
                check_boundaries.reject_change(root, path, b"unchanged", ["test"], "FAIL: guard")
            run.assert_not_called()

    def test_negative_probe_restores_source_on_failure(self):
        with tempfile.TemporaryDirectory() as tmp, patch("check_boundaries.subprocess.run") as run:
            root = Path(tmp)
            path = root / "fixture.c"
            original = b"original\r\n"
            path.write_bytes(original)
            for status, error in ((0, b"FAIL: guard"), (1, b"FAIL: other"), (2, b"FAIL: guard")):
                run.return_value = subprocess.CompletedProcess([], status, stderr=error)
                with self.subTest(status=status), self.assertRaisesRegex(AssertionError, "guard"):
                    check_boundaries.reject_change(root, path, b"changed", ["test"], "FAIL: guard")
                self.assertEqual(path.read_bytes(), original)
            run.side_effect = subprocess.TimeoutExpired("test", 60)
            with self.assertRaises(subprocess.TimeoutExpired):
                check_boundaries.reject_change(root, path, b"changed", ["test"], "FAIL: guard")
            self.assertEqual(path.read_bytes(), original)

    def test_changed_baseline_stops_before_candidate(self):
        with (
            baseline_reports(tracked=2) as root,
            patch("audit.collect") as collect,
            patch("audit.inventory") as inventory,
        ):
            with self.assertRaisesRegex(ValueError, "Baseline changed"):
                audit.main()
            collect.assert_called_once_with({"fixed": b"source"}, root / "baseline")
            inventory.assert_not_called()
            self.assertFalse((root / "new.csv").exists())

    def test_report_limits_console_only(self):
        known = (("x.c", "C-block", "", "known"), 1)
        with (
            baseline_reports(tracked=1) as root,
            patch("audit.inventory", return_value={}),
            patch("audit.prepare_reference", return_value={}),
            patch("audit.formatted", return_value={}),
            patch("audit.subprocess.check_output", return_value="candidate\n"),
        ):
            for count in (0, 1, 40, 41):
                rows = [(("y.c", "C-block", "", str(i)), i) for i in range(1, count + 1)]
                with (
                    self.subTest(count=count),
                    patch("audit.collect", side_effect=[[], [known, *rows], [known]]),
                    patch("sys.stdout", new_callable=io.StringIO) as log,
                ):
                    self.assertEqual(audit.main(), int(count > 0))
                    summary = f"Comparison from {audit.BASE}: 1 diagnostics; current {count + 1}, new {count}"
                    self.assertEqual(
                        log.getvalue().splitlines(),
                        [summary] + [f"y.c:{i}: C-block" for i in range(1, min(count, 40) + 1)],
                    )
                    report = "path,line,rule\n" + "".join(
                        f"y.c,{i},C-block\n" for i in range(1, count + 1)
                    )
                    self.assertEqual((root / "new.csv").read_bytes(), report.encode())
                    self.assertEqual(
                        (root / "revisions.txt").read_bytes(), f"{audit.BASE}\ncandidate\n".encode()
                    )

    def test_summary_report_uses_utf8_and_lf(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "counts.json"
            audit.write_json_report(
                path, {"z": 1, "a": "\u5c40"}, ensure_ascii=False, sort_keys=True
            )
            self.assertEqual(path.read_bytes(), '{\n  "a": "\u5c40",\n  "z": 1\n}\n'.encode())

    def test_failure_report_preserves_evidence_with_lf(self):
        with (
            tempfile.TemporaryDirectory() as tmp,
            patch.dict(os.environ),
            patch.object(check_behavior, "OUTPUT", Path(tmp)),
            patch.object(check_behavior, "test_detector"),
            patch.object(check_behavior, "metadata", return_value={"label": "\u5c40\r\n"}),
            patch.object(check_behavior, "check_pair", side_effect=ValueError("mismatch")),
        ):
            with self.assertRaisesRegex(ValueError, "mismatch"):
                check_behavior.main()
            self.assertEqual(
                (Path(tmp) / "behavior.json").read_bytes(),
                b'{\n  "label": "\\u5c40\\r\\n",\n  "matched": false\n}\n',
            )

    def test_observation_clock(self):
        # Start just before every UTC hour, including the reported 17:59 -> 18:00.
        # Use a child as in the capture driver so the parent timezone stays intact.
        for hour in range(24):
            start = 1797811200 + hour * 3600 + 3599  # 2026-12-21 UTC
            zone = check_behavior.observation_timezone(start)
            with self.subTest(hour=hour, zone=zone):
                actual = subprocess.check_output(
                    [
                        sys.executable,
                        "-c",
                        "import time,sys; print(*(time.localtime(int(t)).tm_hour for t in sys.argv[1:]))",
                        str(start),
                        str(start + 60),
                        str(start + 1200),
                    ],
                    env={**os.environ, "TZ": zone},
                    text=True,
                    timeout=10,
                )
                self.assertEqual(actual.strip(), "13 14 14")

    def test_capture_server_receives_station_timezone(self):
        # The BBS startup replaces inherited TZ with its own --timezone (default UTC).
        with patch.object(sys, "path", [str(check_behavior.ROOT / "tests"), *sys.path]):
            import behavior_capture
            import test_automatic_registration as registration

        for offset in range(-13, 11):
            zone = f"UTC{offset:+d}"
            site = f"Etc/GMT{offset:+d}" if offset else "UTC"
            with self.subTest(zone=zone), patch.object(check_behavior.subprocess, "run") as run:
                check_behavior.run(Path("."), ["driver"], zone=zone)
                env = run.call_args.kwargs["env"]
                self.assertEqual(env["TZ"], zone)
                with (
                    tempfile.TemporaryDirectory() as tmp,
                    patch.dict(os.environ, env),
                    patch.object(
                        registration, "Server", side_effect=RuntimeError("stop")
                    ) as server,
                    patch("builtins.print"),
                    self.assertRaisesRegex(RuntimeError, "stop"),
                ):
                    behavior_capture.terminals(None, Path(tmp), "en", Path(tmp))
                args = server.call_args.kwargs["options"]
                self.assertIn("--timezone", args)
                self.assertEqual(args[args.index("--timezone") + 1], site)

    def test_same_clock_for_both_captures(self):
        with controlled_pair() as (folder, run, observe):
            report = {}
            check_behavior.check_pair(folder, report)
            zone = report["observation_timezone"]
            self.assertEqual(run.call_args.kwargs["zone"], zone)
            self.assertEqual([call.kwargs["zone"] for call in observe.call_args_list], [zone, zone])

    def test_seed_change_stops_before_recording_the_affected_capture(self):
        def capture(root, seed, output, *, zone):
            if root.name == affected:
                (seed / "fixture.bin").write_bytes(b"changed")
            return {"sample": "same"}

        for affected in ("previous", "current"):
            with self.subTest(affected=affected), controlled_pair() as (folder, _, observe):
                observe.side_effect = capture
                report = {}
                with self.assertRaises(ValueError) as error:
                    check_behavior.check_pair(folder, report)
                self.assertEqual(
                    str(error.exception), "Different or missing observation: fixture.bin"
                )
                self.assertNotIn(affected, report)
                if affected == "previous":
                    observe.assert_called_once()
                    self.assertNotIn("current", report)
                else:
                    self.assertEqual(observe.call_count, 2)
                    self.assertEqual(report["previous"], {"sample": "same"})

    def test_output_difference_keeps_both_manifests_and_names_only_the_file(self):
        with controlled_pair() as (folder, _, observe):
            report = {}
            previous = {"flat.json": "original"}
            current = {"flat.json": "changed"}
            observe.side_effect = [previous.copy(), current.copy()]
            with self.assertRaises(ValueError) as error:
                check_behavior.check_pair(folder, report)
            self.assertEqual(str(error.exception), "Different or missing observation: flat.json")
            self.assertEqual(report["previous"], previous)
            self.assertEqual(report["current"], current)

    def test_capture_contract(self):
        names = check_behavior.expected_captures()
        self.assertEqual(len(names), 223)
        for suffix, count in ((".txt", 40), (".bin", 180), (".json", 3)):
            self.assertEqual(sum(name.endswith(suffix) for name in names), count)
        result = dict.fromkeys(names, check_behavior.digest(b"observation"))
        check_behavior.check_captures(result)
        with self.assertRaisesRegex(ValueError, "Unexpected capture"):
            check_behavior.check_captures({**result, "private.txt": "extra"})
        with self.assertRaisesRegex(ValueError, "Empty capture"):
            check_behavior.check_captures({**result, "flat.json": check_behavior.digest(b"")})

    def test_matching_substitutions_are_not_complete_captures(self):
        expected = check_behavior.expected_captures()
        for name in ("erika-k-ja-approval.txt", "big-model-en-40-selector.bin", "structured.json"):
            with self.subTest(name=name):
                result = dict.fromkeys(expected, check_behavior.digest(b"capture"))
                result["other" + Path(name).suffix] = result.pop(name)
                check_behavior.compare(result, result.copy())
                with (
                    patch.object(check_behavior, "run") as run,
                    patch.object(check_behavior, "manifest", return_value=result),
                    self.assertRaisesRegex(ValueError, "Missing capture: " + name),
                ):
                    check_behavior.observe(Path("app"), Path("seed"), Path("out"), zone="UTC+0")
                run.assert_called_once()

    def test_scope(self):
        self.assertEqual(classify(Path("src/manual.inc"), b""), "fragment")
        self.assertEqual(classify(Path("src/display_guides.def"), b""), "definitions")
        self.assertEqual(classify(Path("src/storage_normalized_fields.inc"), b""), "generated")
        self.assertEqual(classify(Path("src/locales/en.def"), b""), "resource")
        self.assertEqual(classify(Path("webui/static/xterm.js"), b""), "vendor")
        self.assertEqual(classify(Path("webui/static/app.js"), b""), "javascript")
        self.assertEqual(classify(Path("rc.d/example"), b"#!/bin/sh"), "shell")
        with self.assertRaises(ValueError):
            classify(Path("src/unknown.rs"), b"")

    def test_scope_precedence_for_scripts_and_protected_paths(self):
        cases = (
            ("third_party/build.py", b"#!/bin/sh", "vendor"),
            ("src/storage_normalized_fields.inc", b"#!/bin/sh", "generated"),
            ("resources/common/en/tool.py", b"#!/bin/sh", "resource"),
            ("evidence/log.sh", b"#!/usr/bin/python", "record"),
            ("debian/rules", b"#!/bin/sh", "make"),
            ("ports/example/Makefile", b"#!/bin/sh", "make"),
            ("tools/example.mk", b"#!/bin/sh", "make"),
            ("tools/example.py", b"#!/bin/sh", "python"),
            ("tools/example.sh", b"#!/usr/bin/env python3", "shell"),
            ("linux/apparmor/helper", b"#!/bin/dash", "shell"),
            ("solaris/method.xml", b"#!/bin/ksh", "shell"),
            ("debian/postinst", b"#!/usr/bin/env bash", "shell"),
            ("ports/tool.conf", b"#!/usr/bin/python3", "python"),
            ("linux/apparmor/local", b"", "apparmor"),
            ("solaris/service.xml", b"", "smf"),
            ("ports/example/files/options.conf", b"", "data"),
            ("debian/control", b"", "package"),
            ("ports/example/pkg-plist", b"", "package"),
            ("docs/manual/LICENSE", b"", "data"),
        )
        for path, first_line, expected in cases:
            with self.subTest(path=path):
                self.assertEqual(source_kind(path, first_line), expected)

    def test_unrecognized_interpreter_prevents_package_fallback(self):
        for path in ("debian/postinst", "ports/helper.conf", "linux/apparmor/helper"):
            with self.subTest(path=path):
                with self.assertRaises(ValueError) as error:
                    source_kind(path, b"#!/bin/fish\n#!/bin/sh")
                self.assertEqual(str(error.exception), f"Unclassified interpreter: {path}")

    def test_include_lookup_prefers_the_referring_directory(self):
        files = {
            "Makefile": b"tool: src/entry.c tests/example.c solaris/helper.h\n",
            "tests/example.c": b'#include "near.h"\n  # include "common.h"\n#include <external.h>\n',
            "tests/near.h": b'#include "parts.inc"\n',
            "tests/parts.inc": b'#include "items.def"\n',
            "tests/items.def": b'#include "gen.h"\n',
            "src/near.h": b"",
            "src/common.h": b"",
            "src/external.h": b"",
            "src/gen.h": b"",
            "notes.txt": b'#include "external.h"\n',
        }
        direct, included, probes = build_inputs(files)
        self.assertEqual(direct, {"src/entry.c", "tests/example.c", "solaris/helper.h"})
        self.assertEqual(
            included,
            {"tests/near.h", "tests/parts.inc", "tests/items.def", "src/common.h", "src/gen.h"},
        )
        self.assertEqual(probes, set())

    def test_reference_labels_do_not_imply_execution(self):
        files = {
            "Makefile": b"runner: tests/direct.c",
            "tests/direct.c": b'#include "local.c"\n',
            "tests/local.c": b"",
            "tests/runner.py": b"tests/direct.c local.c probe.c",
            ".github/workflows/build.yml": b"cc tests/abi.c",
            "scripts/probe.sh": b"cc tests/ci-a.c",
            "README.md": b"tests/unlisted.c",
        }
        direct, included, probes = build_inputs(files)
        self.assertEqual(
            probes,
            {"tests/direct.c", "tests/local.c", "tests/probe.c", "tests/abi.c", "tests/ci-a.c"},
        )
        for name, usage in (
            ("direct.c", "Makefile"),
            ("local.c", "include"),
            ("probe.c", "test/CI reference"),
            ("unlisted.c", "check manually"),
        ):
            with self.subTest(name=name):
                row = audit.scope_row(
                    "tests/" + name, b"", "c", direct=direct, included=included, probes=probes
                )
                self.assertEqual(row[4], usage)

    def test_missing_inputs(self):
        with patch("scope.subprocess.check_output", return_value=b""):
            with self.assertRaises(ValueError):
                inventory(Path.cwd())
        with tempfile.TemporaryDirectory() as tmp, self.assertRaises(ValueError):
            audit.collect({"Makefile": b"all:\n"}, Path(tmp))

    def test_source_tools_share_only_selected_copies_and_cleanup_on_failure(self):
        files = {
            "Makefile": b"runtime: src/a.c src/a.h\n",
            "src/a.c": b"int f(void) { return 1; }\n",
            "src/a.h": b"int f(void);\n",
            "tests/z.py": b"if :\r\n",
            "README.md": b"excluded from tool inputs\n",
        }
        warning = ("tests/z.py", 1, "invalid-syntax", "fixture")

        def lint(root, names):
            copies.append(root)
            self.assertEqual(names, ["tests/z.py"])
            snapshot = {
                p.relative_to(root).as_posix(): p.read_bytes()
                for p in root.rglob("*")
                if p.is_file()
            }
            self.assertEqual(snapshot, {k: files[k] for k in ("src/a.c", "src/a.h", "tests/z.py")})
            yield warning
            if failure == "lint":
                raise RuntimeError(failure)

        def formatting(root, config, c_names, python_names, warnings):
            self.assertEqual(config, audit.ROOT)
            self.assertEqual(copies, [root])
            self.assertTrue(root.is_dir())
            self.assertEqual(c_names, ["src/a.c", "src/a.h"])
            self.assertEqual(python_names, ["tests/z.py"])
            self.assertEqual(warnings, [warning])
            yield "tests/z.py", "ruff-parse-blocked"
            if failure == "format":
                raise RuntimeError(failure)

        for failure in ("lint", "format", None):
            copies = []
            with (
                self.subTest(failure=failure),
                tempfile.TemporaryDirectory() as temp,
                patch("audit.python_warnings", lint),
                patch("audit.measure_format", formatting),
            ):
                output = Path(temp)
                if failure:
                    with self.assertRaisesRegex(RuntimeError, failure):
                        audit.collect(files, output)
                    self.assertEqual(list(output.iterdir()), [])
                else:
                    result = audit.collect(files, output)
                    rules = [key[1] for key, _ in result]
                    self.assertEqual(rules, ["invalid-syntax", "ruff-parse-blocked"])
                    self.assertTrue((output / "counts.json").is_file())
                self.assertEqual(len(copies), 1)
                self.assertFalse(copies[0].exists())

    def test_tool_failures(self):
        for failure in (FileNotFoundError(), subprocess.CompletedProcess([], 2)):
            with self.subTest(failure=failure), patch("audit.subprocess.run") as run:
                if isinstance(failure, Exception):
                    run.side_effect = failure
                else:
                    run.return_value = failure
                with self.assertRaises((FileNotFoundError, RuntimeError)):
                    list(audit.python_warnings(Path.cwd(), ["example.py"]))

    def test_tool_batches_preserve_order(self):
        root = Path.cwd()
        names = [f"src/item{i}.py" for i in range(121)]
        with patch("audit.subprocess.run") as run:
            self.assertEqual(list(audit.python_warnings(root, [])), [])
            with self.assertRaisesRegex(ValueError, "Invalid formatting inventory"):
                list(measure_format(root, audit.ROOT, ["a.c"], [], []))
            run.assert_not_called()

        for count, sizes in ((60, [60]), (61, [60, 1]), (120, [60, 60]), (121, [60, 60, 1])):
            inputs = names[:count]
            with self.subTest(count=count), patch("audit.subprocess.run") as run:
                run.return_value = subprocess.CompletedProcess([], 0, b"[]")
                self.assertEqual(list(audit.python_warnings(root, inputs)), [])
                self.assertEqual(list(measure_format(root, audit.ROOT, ["a.c"], inputs, [])), [])
                paths = []
                for call in run.call_args_list:
                    command = call.args[0]
                    paths.append(command[command.index("--") + 1 :])
                self.assertEqual([len(batch) for batch in paths], sizes + [1] + sizes)
                self.assertEqual([p for batch in paths for p in batch], inputs + ["a.c"] + inputs)

    def test_ruff_report_must_match_the_current_batch(self):
        root = Path.cwd()
        names = [f"item{i}.py" for i in range(61)]
        item = {
            "filename": str(root / names[0]),
            "code": "F821",
            "location": {"row": 1},
            "message": "sample",
        }
        for status, reports, reason in (
            (0, [item], "Inconsistent Ruff output"),
            (1, [], "Inconsistent Ruff output"),
            (1, {"warning": item}, "Inconsistent Ruff output"),
            (1, [dict(item, code="E902")], "Bad Ruff input"),
            (1, [dict(item, filename=str(root / names[-1]))], "Bad Ruff input"),
        ):
            result = subprocess.CompletedProcess([], status, json.dumps(reports).encode("utf-8"))
            with self.subTest(reports=reports), patch("audit.subprocess.run", return_value=result):
                with self.assertRaisesRegex(ValueError, reason):
                    list(audit.python_warnings(root, names))

    def test_format_report_is_scoped_to_one_invocation(self):
        root = Path.cwd()
        names = [f"source {i}.py" for i in range(61)]
        clean = subprocess.CompletedProcess([], 0, "")
        message = f"Would reformat: {names[0]}\n"
        for code, output, reason in (
            (1, "no filenames", "output"),
            (2, message, "output"),
            (1, message + f"Would reformat: {names[-1]}\n", "output"),
            (1, message + "error: failed to load configuration", "formatter error"),
        ):
            with self.subTest(code=code, output=output), patch("formatting.subprocess.run") as run:
                run.side_effect = [clean, subprocess.CompletedProcess([], code, output)]
                with self.assertRaisesRegex(RuntimeError, reason):
                    list(measure_format(root, audit.ROOT, ["one.c"], names, []))
                self.assertEqual(run.call_count, 2)

    def test_format_inventory_separates_parse_errors_and_deduplicates_paths(self):
        files = ["test.py", "a.py", "b.py", "other.py"]
        warnings = [(name, 1, "invalid-syntax", "") for name in ("test.py", "other.py")]
        reported = ":1:2: error: code should be clang-formatted [-Wclang-format-violations]\n"
        clang = "".join(path + reported for path in ("b.c", "a.c", "b.c"))
        ruff = "Would reformat: b.py\nWould reformat: a.py\nWould reformat: a.py\n"
        with patch("formatting.subprocess.run") as run:
            run.side_effect = [subprocess.CompletedProcess([], 1, text) for text in (clang, ruff)]
            results = list(measure_format(Path.cwd(), audit.ROOT, ["b.c", "a.c"], files, warnings))
            command = run.call_args.args[0]
            self.assertEqual(command[command.index("--") + 1 :], ["a.py", "b.py"])
        self.assertEqual(
            results,
            [
                ("a.c", "clang-format"),
                ("b.c", "clang-format"),
                ("a.py", "ruff-format"),
                ("b.py", "ruff-format"),
                ("other.py", "ruff-parse-blocked"),
                ("test.py", "ruff-parse-blocked"),
            ],
        )

    def test_read_only_format_comparison(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            bad = {"one.c": b"int  x;\n", "two.py": b"x=1\n"}
            for name, data in bad.items():
                (root / name).write_bytes(data)
            self.assertEqual(
                list(measure_format(root, audit.ROOT, ["one.c"], ["two.py"], [])),
                [("one.c", "clang-format"), ("two.py", "ruff-format")],
            )
            for name, data in bad.items():
                self.assertEqual((root / name).read_bytes(), data)
            (root / "one.c").write_bytes(b"int x;\n")
            (root / "two.py").write_bytes(b"x = 1\n")
            self.assertEqual(list(measure_format(root, audit.ROOT, ["one.c"], ["two.py"], [])), [])
            with patch(
                "formatting.subprocess.run",
                return_value=subprocess.CompletedProcess([], 1, "broken"),
            ):
                with self.assertRaises(RuntimeError):
                    list(measure_format(root, audit.ROOT, ["one.c"], ["two.py"], []))

    def test_real_ruff_warning(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            path = root / "example.py"
            path.write_bytes(b"print(unknown_name)\n")
            results = list(audit.python_warnings(root, [path.name]))
            self.assertEqual([entry[:3] for entry in results], [("example.py", 1, "F821")])
            path.write_bytes(b"print(42)\n")
            self.assertEqual(list(audit.python_warnings(root, [path.name])), [])

    def test_python_line_endings_match_ruff_locations(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            name = "example.py"
            old = b"x = 1\rprint(missing)\n"
            new = b"x = 1\ry = missing\n"
            results = []
            for data in (old, new, b"x = 1\rprint(missing)\r", b"x = 1\r\nprint(missing)\r\n"):
                (root / name).write_bytes(data)
                reports = list(audit.python_warnings(root, [name]))
                self.assertEqual([row[:3] for row in reports], [(name, 2, "F821")])
                results.append(audit.fingerprints({name: data}, reports))
                row = audit.scope_row(
                    name, data, "python", direct=set(), included=set(), probes=set()
                )
                self.assertEqual(row[-1], 2)
            self.assertEqual(list(audit.additions(results[0], results[1])), [(name, 2, "F821")])
            self.assertEqual(results[2], results[3])

    def test_diagnostic_rows_are_one_based(self):
        files = {"one.c": b"first\nlast"}
        for row in (0, -1, True, 1.0, 3):
            with self.subTest(row=row), self.assertRaisesRegex(ValueError, "one.c"):
                audit.fingerprints(files, [("one.c", row, "C-block", "")])

    def test_c_diagnostic_rows_follow_tree_sitter(self):
        source = b"int f(int i) {\r if (i) return 1;\n return 0;\n}\n"
        warnings = measure(new_parser(), source, False)[2]
        self.assertEqual(warnings, [("C-block", 1)])
        report = [("one.c", 1, "C-block", "")]
        self.assertNotEqual(
            audit.fingerprints({"one.c": source}, report),
            audit.fingerprints({"one.c": source.replace(b"return 1", b"return 2")}, report),
        )

    def test_script_classification_stops_at_the_first_line_or_limit(self):
        self.assertEqual(source_kind("tool", b"#!/bin/sh\npython foo.py"), "shell")
        self.assertEqual(source_kind("tool", b"#!/usr/bin/env python3\n"), "python")
        with self.assertRaisesRegex(ValueError, "interpreter"):
            source_kind("tool", b"#!" + b" " * 158 + b"python")

    def test_same_count_different_violation(self):
        warning = ("x.c", 1, "C-block", "")
        first = audit.fingerprints({"x.c": b"if (x) return;"}, [warning])
        other = audit.fingerprints({"x.c": b"if (y) return;"}, [warning])
        self.assertEqual(list(audit.additions(first, other)), [("x.c", 1, "C-block")])
        self.assertEqual(list(audit.additions(first, first + first)), [("x.c", 1, "C-block")])
        self.assertEqual(list(audit.additions(first, first)), [])

    def test_measurements(self):
        source = b"""int f(int x)
{
    if (x) { return 1; }
    else if (x + 1) { while (x) { x--; } }
    return 0;
}
"""
        functions, _, warnings = measure(new_parser(), source, False)
        self.assertEqual(functions, [("f", 2, 5, 2)])
        self.assertEqual(warnings, [])
        damaged = source.replace(b"{ return 1; }", b"return 1;")
        self.assertEqual(measure(new_parser(), damaged, False)[2], [("C-block", 3)])
        self.assertTrue(measure(new_parser(), b"int bad( {", False)[2])

    def test_else_if_depth_ignores_comments_but_counts_nested_statements(self):
        source = b"""void visit(int n) {
    if (n) {}
    else /* first */ if (n + 1) {}
    else /* second */ if (n - 1) {}
    else { if (n) {} }
}
"""
        parser = new_parser()
        functions, _, warnings = measure(parser, source, False)
        self.assertEqual(functions, [("visit", 1, 6, 2)])
        self.assertEqual(warnings, [])

        unbraced = source.replace(b" { if (n) {} }", b"\n        while (n)\n            --n;")
        functions, _, warnings = measure(parser, unbraced, False)
        self.assertEqual(functions, [("visit", 1, 8, 2)])
        self.assertEqual(warnings, [("C-block", 5), ("C-block", 6)])

    def test_control_depth_includes_switch_and_loop_bodies(self):
        source = b"""void nested(int n) {
    for (;;) {
        switch (n) {
        case 1:
            if (n) {
                do { --n; } while (n);
            }
        }
    }
}
"""
        parser = new_parser()
        functions, _, warnings = measure(parser, source, False)
        self.assertEqual(functions, [("nested", 1, 10, 4)])
        self.assertEqual(warnings, [])
        unbraced = source.replace(b"{ --n; }", b"--n;")
        self.assertEqual(measure(parser, unbraced, False)[2], [("C-block", 6)])

    def test_pointer_returns_and_function_pointer_data(self):
        source = b"const char *title(void);\nvoid (*hook)(int);\ntypedef int Count;\n"
        _, docs, _ = measure(new_parser(), source, True)
        self.assertEqual(docs, [("prototype", 1, "title"), ("typedef", 3, "Count")])


if __name__ == "__main__":
    unittest.main()
