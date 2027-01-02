"""Boundary fixtures for generated member API documentation."""

from contextlib import ExitStack, contextmanager, nullcontext
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET
import zipfile

import api_docs
from scope import classify

CONTRACT = """
<memberdef kind="function"><name>write_row</name><type>int</type>
<param><type>int</type><declname>fd</declname></param>
<briefdescription><para>Write one record.</para></briefdescription>
<detaileddescription>
<parameterlist kind="param"><parameteritem>
<parameternamelist><parametername>fd</parametername></parameternamelist>
<parameterdescription>Borrowed descriptor.</parameterdescription>
</parameteritem></parameterlist>
<simplesect kind="return">Whether the write succeeded.</simplesect>
</detaileddescription></memberdef>"""


class SourceInventoryTests(unittest.TestCase):
    def setUp(self):
        self.populate(api_docs.SOURCES)

    def populate(self, sources):
        self.config = ET.Element("doxyfile")
        self.inputs = ET.SubElement(self.config, "option", id="INPUT")
        self.index = ET.Element("doxygenindex")
        for number, name in enumerate(sources):
            ET.SubElement(self.inputs, "value").text = "src/" + name
            entry = ET.SubElement(self.index, "compound", kind="file", refid=f"page_{number}")
            ET.SubElement(entry, "name").text = name

    def test_index_order_is_independent_of_input_order(self):
        self.index[:] = reversed(self.index)
        ET.SubElement(self.index, "compound", kind="struct", refid="structUser")
        pages = api_docs.documentation_files(self.config, self.index)
        self.assertEqual(set(pages), set(api_docs.SOURCES))
        self.assertIn("group_epoch_internal.h", pages)
        self.assertIn("application_repository.h", pages)

    def test_journal_and_runtime_headers_are_checked(self):
        headers = api_docs.EXTRA_HEADERS
        self.assertIn("vault_policy.h", headers)
        self.assertIn("vault_record.h", headers)
        self.assertIn("journal_io.h", headers)
        self.assertIn("journal_lock.h", headers)
        for name in (
            "durable.h",
            "record_bytes.h",
            "journal_text.h",
            "journal_number.h",
            "journal_retention.h",
            "runtime_transfer.h",
            "runtime_zmodem.h",
            "runtime_io.h",
            "runtime_stream.h",
            "runtime_channel.h",
            "runtime_interactive.h",
            "runtime_door.h",
            "doors.h",
            "runtime_peers.h",
            "runtime_lifecycle.h",
            "runtime_watch.h",
            "runtime_deadlines.h",
            "runtime_socket.h",
            "runtime_poll.h",
            "zmodem_host.h",
            "transfer_mode.h",
            "transfer_line.h",
            "transfer_payload.h",
            "session.h",
            "session_io.h",
            "runtime_records.h",
            "runtime_userlog.h",
            "userlog_read.h",
            "userlog.h",
            "runtime_display.h",
            "runtime_options.h",
            "runtime_presentation.h",
            "runtime_site.h",
            "runtime_limits.h",
            "runtime_limit_config.h",
        ):
            self.assertIn(name, headers)

    def test_board_reply_contracts_are_checked(self):
        for name in (
            "board_request.h",
            "board_article_pages.h",
            "board_member_pages.h",
            "board_mail_pages.h",
        ):
            with self.subTest(name=name):
                self.assertIn(name, api_docs.EXTRA_HEADERS)

    def test_board_and_storage_headers_are_checked(self):
        headers = api_docs.EXTRA_HEADERS
        for name in (
            "board.h",
            "catalog.h",
            "catalog_update_scope.h",
            "moderation.h",
            "extras.h",
            "worker_thread.h",
            "board_worker.h",
            "board_store.h",
            "board_journal.h",
            "board_record.h",
            "db_index.h",
            "board_index.h",
            "board_thread.h",
            "board_branch.h",
            "board_access.h",
            "board_moves.h",
            "mail_files.h",
            "vault_bridge.h",
            "vault_descriptor.h",
            "vault_payload.h",
            "vault_staging.h",
            "vault_paths.h",
            "vault_files.h",
            "vault_disk_usage.h",
            "vault_access.h",
            "vault_index.h",
            "vault.h",
            "chat.h",
            "board_feature_store.h",
            "board_subscriptions.h",
            "board_traversal.h",
            "profile_store.h",
            "transfer.h",
            "upload_status.h",
            "mailbox.h",
            "mail_attachments.h",
            "session_transfer_input.h",
            "session_transfer_keys.h",
            "board_dispatch.h",
            "board_features.h",
            "board_conference.h",
            "vault_worker.h",
            "vault_worker_session.h",
            "download.h",
            "download_line.h",
            "download_report.h",
        ):
            self.assertIn(name, headers)

    def test_extra_headers_have_their_own_inventory(self):
        headers = api_docs.EXTRA_HEADERS
        self.assertTrue(set(headers).isdisjoint(api_docs.SOURCES))
        self.assertEqual(len(headers), len(set(headers)))
        with self.assertRaisesRegex(ValueError, "INPUT"):
            api_docs.documentation_files(self.config, self.index, headers)

        self.populate(headers)
        pages = api_docs.documentation_files(self.config, self.index, headers)
        self.assertEqual(set(pages), set(headers))
        with self.assertRaisesRegex(ValueError, "INPUT"):
            api_docs.documentation_files(self.config, self.index)
        del self.index[-1]
        with self.assertRaisesRegex(ValueError, "missing from documentation"):
            api_docs.documentation_files(self.config, self.index, headers)

    def test_disappearing_input_and_page_are_not_a_smaller_contract(self):
        del self.inputs[-1]
        del self.index[-1]
        with self.assertRaisesRegex(ValueError, "INPUT"):
            api_docs.documentation_files(self.config, self.index)

    def test_duplicate_and_unreviewed_input_paths(self):
        for path in (self.inputs[0].text, "other/members.h", "src/../members.h", "src/new.h"):
            with self.subTest(path=path), self.assertRaisesRegex(ValueError, "INPUT"):
                self.inputs[-1].text = path
                api_docs.documentation_files(self.config, self.index)

    def test_each_configured_file_requires_a_page(self):
        for sources in (api_docs.SOURCES, api_docs.EXTRA_HEADERS):
            self.populate(sources)
            for pos, page in enumerate(list(self.index)):
                with self.subTest(name=page.findtext("name")):
                    self.index.remove(page)
                    with self.assertRaisesRegex(ValueError, "missing from documentation"):
                        api_docs.documentation_files(self.config, self.index, sources)
                    self.index.insert(pos, page)

    def test_index_rejects_duplicate_or_unreviewed_files(self):
        for name in (self.index[0].findtext("name"), "foreign.h"):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "API file"):
                self.index[-1].find("name").text = name
                api_docs.documentation_files(self.config, self.index)

    def test_function_ids_are_unique_across_file_pages(self):
        for page in self.index[:2]:
            member = ET.SubElement(page, "member", kind="function", refid="same")
            ET.SubElement(member, "name").text = "members_compact"
        with self.assertRaisesRegex(ValueError, "across files"):
            api_docs.function_index(self.index)
        member.set("refid", "definition")
        pages, targets = api_docs.function_index(self.index)
        self.assertEqual(targets, {"same", "definition"})
        self.assertEqual(pages["page_1"], {"definition": "members_compact"})

    def test_file_functions_require_matching_index_entries(self):
        member = ET.SubElement(self.index[0], "member", kind="function", refid="first")
        ET.SubElement(member, "name").text = "write_row"
        ET.SubElement(self.index[0], "member", kind="typedef", refid="type")
        pages, targets = api_docs.function_index(self.index)
        self.assertEqual(targets, {"first"})
        function = ET.fromstring(CONTRACT)
        function.set("id", "first")
        expected = pages["page_0"]
        api_docs.check_function_index("page_0", [function], expected)
        for changed in (
            {},
            {"extra": "write_row"},
            {"first": "other"},
            {"first": "write_row", "extra": "other"},
        ):
            with self.subTest(index=changed), self.assertRaisesRegex(ValueError, "page_0"):
                api_docs.check_function_index("page_0", [function], changed)
        with self.assertRaisesRegex(ValueError, "duplicate"):
            api_docs.check_function_index("page_0", [function, function], expected)
        del function.attrib["id"]
        with self.assertRaisesRegex(ValueError, "invalid"):
            api_docs.check_function_index("page_0", [function], expected)

    @staticmethod
    def write_function_page(root, entry, names):
        """Keep the file XML and HTML anchors in sync with this file's index entry."""
        prefix = entry.attrib["refid"]
        page = ET.Element("doxygen")
        anchors = []
        for pos, name in enumerate(names):
            refid = f"{prefix}_1item{pos}"
            member = ET.SubElement(entry, "member", kind="function", refid=refid)
            ET.SubElement(member, "name").text = name
            function = ET.fromstring(CONTRACT)
            function.set("id", refid)
            function.find("name").text = name
            page.append(function)
            anchors.append(f'<a id="item{pos}"></a>')
        (root / "html" / f"{prefix}.html").write_text("".join(anchors), encoding="utf-8")
        ET.ElementTree(page).write(root / "xml" / f"{prefix}.xml")

    def write_function_pages(self, root, pages):
        """Generate pages independently of the C declarations under test."""
        self.populate(pages)
        for entry in self.index:
            self.write_function_page(root, entry, pages[entry.findtext("name")])
        ET.ElementTree(self.config).write(root / "xml/Doxyfile.xml")
        ET.ElementTree(self.index).write(root / "xml/index.xml")

    @contextmanager
    def documentation_root(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(api_docs, "ROOT", Path(tmp)):
            root = Path(tmp)
            for folder in ("src", "html", "xml"):
                (root / folder).mkdir()
            yield root

    def test_xml_cannot_change_whether_a_function_returns_a_value(self):
        with self.documentation_root() as root:
            self.write_function_pages(root, {"example.h": ["write_row"]})
            header = root / "src/example.h"
            path = root / "xml/page_0.xml"
            document = ET.parse(path)
            function = document.find(".//memberdef")
            header.write_text("void write_row(int fd);\n", encoding="utf-8")
            with self.subTest(result="void"), self.assertRaisesRegex(ValueError, "C return"):
                api_docs.verify_pages(root, ("example.h",))
            function.find("type").text = "void"
            detail = function.find("detaileddescription")
            detail.remove(detail.find("simplesect"))
            document.write(path)
            self.assertEqual(api_docs.verify_pages(root, ("example.h",)), 1)
            for result in ("int", "void *", "const void **"):
                header.write_text(f"{result} write_row(int fd);\n", encoding="utf-8")
                with self.subTest(result=result), self.assertRaisesRegex(ValueError, "C return"):
                    api_docs.verify_pages(root, ("example.h",))

    def test_conditional_definitions_cannot_disagree_on_void(self):
        with self.documentation_root() as root:
            self.write_function_pages(root, {"example.h": ["write_row"]})
            (root / "src/example.h").write_text(
                "#ifdef ALT\nvoid write_row(int fd);\n#else\nint write_row(int fd);\n#endif\n",
                encoding="utf-8",
            )
            with self.assertRaisesRegex(ValueError, "write_row: .*C return"):
                api_docs.verify_pages(root, ("example.h",))

    def test_coalesced_compaction_must_match_the_documented_declaration(self):
        pages = {"members.h": ["members_compact"], "member_snapshot.c": []}
        with self.documentation_root() as root:
            self.write_function_pages(root, pages)
            (root / "src/members.h").write_text("int members_compact(int fd);\n", encoding="utf-8")
            for source in (
                "int members_compact(int other) { return other; }",
                "void members_compact(int fd) {}",
                "int members_compact(int fd);",
            ):
                (root / "src/member_snapshot.c").write_text(source, encoding="utf-8")
                with (
                    self.subTest(source=source),
                    self.assertRaisesRegex(ValueError, "members_compact"),
                ):
                    api_docs.verify_pages(root, tuple(pages))

    def test_consistent_xml_cannot_override_c_parameter_names_or_arity(self):
        with self.documentation_root() as root:
            self.write_function_pages(root, {"example.h": ["write_row"]})
            header = root / "src/example.h"
            for args in ("int other", "int fd, int flags", "void", "int"):
                header.write_text(f"int write_row({args});\n", encoding="utf-8")
                with (
                    self.subTest(args=args),
                    self.assertRaisesRegex(ValueError, "write_row: .*C parameter"),
                ):
                    api_docs.verify_pages(root, ("example.h",))

    def test_parameter_order_comes_from_c_not_doc_prose_or_callback_arguments(self):
        with self.documentation_root() as root:
            self.write_function_pages(root, {"example.h": ["write_row"]})
            path = root / "xml/page_0.xml"
            document = ET.parse(path)
            function = document.find(".//memberdef")
            second = ET.SubElement(function, "param")
            ET.SubElement(second, "type").text = "int"
            ET.SubElement(second, "declname").text = "flags"
            names = function.find(".//parameternamelist")
            label = ET.Element("parametername")
            label.text = "flags"
            names.insert(0, label)
            document.write(path)
            header = root / "src/example.h"
            header.write_text("int write_row(int (*fd)(int arg), int flags);\n", encoding="utf-8")
            self.assertEqual(api_docs.verify_pages(root, ("example.h",)), 1)
            header.write_text("int write_row(int flags, int (*fd)(int arg));\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "write_row: .*C parameter"):
                api_docs.verify_pages(root, ("example.h",))

    def test_conditional_definitions_must_agree_on_documented_names(self):
        with self.documentation_root() as root:
            self.write_function_pages(root, {"example.h": ["write_row"]})
            header = root / "src/example.h"
            source = (
                "#ifdef ALT\nint write_row(long fd) { return 0; }\n#else\n"
                "int write_row(int fd) { return 1; }\n#endif\n"
            )
            header.write_text(source, encoding="utf-8")
            self.assertEqual(api_docs.verify_pages(root, ("example.h",)), 1)
            header.write_text(source.replace("long fd", "long handle"), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "write_row: .*C parameter"):
                api_docs.verify_pages(root, ("example.h",))

    def test_matching_generated_files_cannot_invent_declarations(self):
        with self.documentation_root() as root:
            header = root / "src/example.h"
            header.write_text("int write_row(int fd);\n", encoding="utf-8")
            self.write_function_pages(root, {"example.h": ["write_row"]})
            self.assertEqual(api_docs.verify_pages(root, ("example.h",)), 1)
            for label in ("write_row", "stale"):
                self.write_function_pages(root, {"example.h": ["write_row", label]})
                with self.subTest(label=label), self.assertRaisesRegex(ValueError, label):
                    api_docs.verify_pages(root, ("example.h",))

    def test_compaction_definition_may_share_only_its_own_header_entry(self):
        sources = ("members.h", "member_snapshot.c")
        compact, other = "members_compact", "write_row"
        with self.documentation_root() as root:
            (root / "src/members.h").write_text(
                "int members_compact(int fd);\nint write_row(int fd);\n", encoding="utf-8"
            )
            (root / "src/member_snapshot.c").write_text(
                "int members_compact(int fd) { return fd; }\n"
                "int write_row(int fd) { return fd; }\n",
                encoding="utf-8",
            )
            for definitions in ([other], [other, compact]):
                pages = {"members.h": [compact, other], "member_snapshot.c": definitions}
                self.write_function_pages(root, pages)
                self.assertEqual(api_docs.verify_pages(root, sources), 2)
            for header, definitions, missing in (
                ([other], [compact, other], compact),
                ([other], [other], compact),
                ([compact, other], [compact], other),
            ):
                pages = {"members.h": header, "member_snapshot.c": definitions}
                self.write_function_pages(root, pages)
                with (
                    self.subTest(pages=pages),
                    self.assertRaisesRegex(ValueError, f"missing functions.*{missing}"),
                ):
                    api_docs.verify_pages(root, sources)

    def test_coalesced_definition_still_needs_its_index_entry_and_html_page(self):
        pages = {"members.h": ["members_compact"], "member_snapshot.c": []}
        sources = tuple(pages)
        with self.documentation_root() as root:
            (root / "src/members.h").write_text("int members_compact(int fd);\n", encoding="utf-8")
            (root / "src/member_snapshot.c").write_text(
                "int members_compact(int fd) { return fd; }\n", encoding="utf-8"
            )
            self.write_function_pages(root, pages)
            self.assertEqual(api_docs.verify_pages(root, sources), 1)
            del self.index[1]
            ET.ElementTree(self.index).write(root / "xml/index.xml")
            with self.assertRaisesRegex(ValueError, "missing from documentation.*member_snapshot"):
                api_docs.verify_pages(root, sources)
            self.write_function_pages(root, pages)
            (root / "html/page_1.html").rename(root / "html/stale.html")
            with self.assertRaisesRegex(ValueError, "page_1: missing HTML page"):
                api_docs.verify_pages(root, sources)

    def test_index_requires_unique_local_page_identifiers(self):
        for refid in ("", "../outside", self.index[0].get("refid")):
            with self.subTest(refid=refid), self.assertRaisesRegex(ValueError, "page identifier"):
                self.index[-1].set("refid", refid)
                api_docs.documentation_files(self.config, self.index)


class ArchiveTests(unittest.TestCase):
    @staticmethod
    def write_page(config, output):
        output.mkdir()
        (output / "index.html").write_text(config, encoding="utf-8")

    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        self.root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        self.config = self.root / "Doxyfile"
        self.config.write_text("member configuration", encoding="utf-8")
        self.target = self.root / "build/quality/member-api.zip"
        stack.enter_context(patch("builtins.print"))
        stack.enter_context(patch.object(api_docs, "ROOT", self.root))
        self.build = stack.enter_context(
            patch.object(api_docs, "build", side_effect=self.write_page)
        )
        self.members = stack.enter_context(patch.object(api_docs, "verify"))
        self.additional = stack.enter_context(
            patch.object(api_docs, "verify_pages", return_value=63)
        )

    def test_archive_lifecycle(self):
        api_docs.main()
        self.members.assert_called_once()
        self.additional.assert_not_called()
        api_docs.main(extra_headers=True)
        self.assertEqual(self.members.call_count, 2)
        self.additional.assert_called_once()
        self.assertEqual(self.additional.call_args.args[1], api_docs.EXTRA_HEADERS)
        with zipfile.ZipFile(self.target) as archive:
            self.assertEqual(archive.namelist(), ["index.html"])
            self.assertEqual(archive.read("index.html"), b"member configuration")

    def assert_only_archive(self):
        self.assertEqual(list((self.root / "build").iterdir()), [self.target.parent])
        self.assertEqual(list(self.target.parent.iterdir()), [self.target])

    def prepare_update(self):
        api_docs.main(extra_headers=True)
        self.assert_only_archive()
        self.config.write_text("changed configuration", encoding="utf-8")
        return self.target.read_bytes()

    def test_extra_verification_failure_preserves_archive(self):
        before = self.prepare_update()
        self.additional.side_effect = ValueError("missing page")
        with self.assertRaisesRegex(ValueError, "missing page"):
            api_docs.main(extra_headers=True)
        self.assertEqual(self.target.read_bytes(), before)
        self.assert_only_archive()

    def test_first_build_failure_leaves_no_archive(self):
        def fail_build(config, output):
            self.write_page(config, output)
            raise OSError("generator stopped")

        self.build.side_effect = fail_build
        with self.assertRaisesRegex(OSError, "generator stopped"):
            api_docs.main(extra_headers=True)
        self.members.assert_not_called()
        self.additional.assert_not_called()
        self.assertEqual(list((self.root / "build").rglob("*")), [self.target.parent])

    def test_member_verification_failure_stops_before_extra_build(self):
        before = self.prepare_update()
        self.build.reset_mock()
        self.additional.reset_mock()
        self.members.side_effect = ValueError("missing graph")
        with self.assertRaisesRegex(ValueError, "missing graph"):
            api_docs.main(extra_headers=True)
        self.build.assert_called_once()
        self.additional.assert_not_called()
        self.assertEqual(self.target.read_bytes(), before)
        self.assert_only_archive()

    def test_extra_build_failure_preserves_archive(self):
        before = self.prepare_update()

        def fail_extra(config, output):
            self.write_page(config, output)
            if self.build.call_count == 2:
                raise OSError("extra generator stopped")

        self.build.reset_mock()
        self.build.side_effect = fail_extra
        self.additional.reset_mock()
        with self.assertRaisesRegex(OSError, "extra generator stopped"):
            api_docs.main(extra_headers=True)
        self.additional.assert_not_called()
        self.assertEqual(self.target.read_bytes(), before)
        self.assert_only_archive()

    def test_partial_zip_is_discarded(self):
        def fail_archive(base, kind, output):
            self.assertEqual(kind, "zip")
            self.assertIn(self.root, Path(base).parents)
            Path(base + ".zip").write_bytes(b"incomplete")
            raise OSError("archive interrupted")

        before = self.prepare_update()
        with (
            patch.object(api_docs.shutil, "make_archive", side_effect=fail_archive),
            self.assertRaisesRegex(OSError, "archive interrupted"),
        ):
            api_docs.main()
        self.assertEqual(self.target.read_bytes(), before)
        self.assert_only_archive()

    def test_replacement_failure_and_retry(self):
        before = self.prepare_update()
        with (
            patch.object(Path, "replace", side_effect=OSError("target busy")),
            self.assertRaisesRegex(OSError, "target busy"),
        ):
            api_docs.main(extra_headers=True)
        self.assertEqual(self.target.read_bytes(), before)
        self.assert_only_archive()

        api_docs.main(extra_headers=True)
        self.assert_only_archive()
        with zipfile.ZipFile(self.target) as archive:
            self.assertEqual(archive.namelist(), ["index.html"])
            self.assertEqual(archive.read("index.html"), b"changed configuration")


class DocumentationTests(unittest.TestCase):
    def test_exact_configuration_path(self):
        self.assertEqual(classify(Path("Doxyfile"), b""), "data")
        with self.assertRaises(ValueError):
            classify(Path("unreviewed/Doxyfile"), b"")

    def test_contract(self):
        api_docs.check_function(ET.fromstring(CONTRACT))
        for text in ("Write one record.", "Borrowed descriptor.", "Whether the write succeeded."):
            with self.subTest(text=text), self.assertRaises(ValueError):
                api_docs.check_function(ET.fromstring(CONTRACT.replace(text, "")))

    def test_grouped_parameter_names_match_the_declaration_once_each(self):
        function = ET.fromstring(CONTRACT)
        second = ET.SubElement(function, "param")
        ET.SubElement(second, "type").text = "int"
        ET.SubElement(second, "declname").text = "size"
        names = function.find(".//parameternamelist")
        label = ET.SubElement(names, "parametername")
        label.text = "size"
        api_docs.check_function(function)
        label.text = "fd"
        with self.assertRaisesRegex(ValueError, "write_row: expected parameters"):
            api_docs.check_function(function)

    def test_incomplete_parameter_groups_cannot_borrow_a_valid_entry(self):
        for case in ("empty list", "description only", "extra blank description"):
            with self.subTest(case=case):
                function = ET.fromstring(CONTRACT)
                detail = function.find("detaileddescription")
                if case == "extra blank description":
                    item = detail.find("parameterlist/parameteritem")
                    ET.SubElement(item, "parameterdescription").text = " "
                else:
                    group = ET.SubElement(detail, "parameterlist", kind="param")
                    if case == "description only":
                        item = ET.SubElement(group, "parameteritem")
                        ET.SubElement(item, "parameterdescription").text = "No name."
                with self.assertRaisesRegex(ValueError, "write_row: .*parameter"):
                    api_docs.check_function(function)

    def test_contract_requires_types_even_with_matching_descriptions(self):
        for path in ("type", "param/type"):
            for value in (None, "  "):
                with self.subTest(path=path, value=value):
                    function = ET.fromstring(CONTRACT)
                    node = function.find(path)
                    if value is None:
                        function.find(path + "/..").remove(node)
                    else:
                        node.text = value
                    with self.assertRaisesRegex(ValueError, "write_row: missing .*type"):
                        api_docs.check_function(function)

    def test_type_reference_inside_xml_is_a_real_type(self):
        function = ET.fromstring(CONTRACT.replace("<type>int</type>", "<type><ref>Id</ref></type>"))
        api_docs.check_function(function)

    def test_an_unnamed_void_cannot_hide_among_parameters(self):
        function = ET.fromstring(CONTRACT)
        ET.SubElement(ET.SubElement(function, "param"), "type").text = "void"
        with self.assertRaisesRegex(ValueError, "write_row: expected parameters"):
            api_docs.check_function(function)

    def test_void_placeholder_and_return_type_are_independent(self):
        function = ET.fromstring(
            '<memberdef kind="function"><name>flush</name><type>void</type>'
            '<param><type>void</type></param>'
            '<briefdescription><para>Flush output.</para></briefdescription></memberdef>'
        )
        api_docs.check_function(function)
        function.find("type").text = "int"
        with self.assertRaisesRegex(ValueError, "flush: missing return value"):
            api_docs.check_function(function)
        function.find("type").text = "void"
        function.find("param/type").text = "int"
        with self.assertRaisesRegex(ValueError, "flush: expected parameters"):
            api_docs.check_function(function)

    @staticmethod
    def add_return_codes(detail):
        codes = ET.SubElement(detail, "parameterlist", kind="retval")
        for code, description in (("1", "Written."), ("0", "Failed.")):
            item = ET.SubElement(codes, "parameteritem")
            names = ET.SubElement(item, "parameternamelist")
            ET.SubElement(names, "parametername").text = code
            ET.SubElement(item, "parameterdescription").text = description
        return codes

    def test_return_code_labels_are_unique_across_the_whole_function(self):
        for separate in (False, True):
            with self.subTest(separate=separate):
                function = ET.fromstring(CONTRACT)
                detail = function.find("detaileddescription")
                first = self.add_return_codes(detail)
                if separate:
                    second = self.add_return_codes(detail)
                    second.find(".//parametername").text = "-1"
                else:
                    first.find(".//parametername").text = "0"
                with self.assertRaisesRegex(ValueError, "write_row: duplicate return value 0"):
                    api_docs.check_function(function)

    def test_return_codes_need_individual_descriptions(self):
        function = ET.fromstring(CONTRACT)
        detail = function.find("detaileddescription")
        detail.remove(detail.find("simplesect"))
        codes = self.add_return_codes(detail)
        api_docs.check_function(function)
        for node in codes.findall(".//parameterdescription"):
            original = node.text
            node.text = " "
            with self.subTest(code=original), self.assertRaisesRegex(ValueError, "return value"):
                api_docs.check_function(function)
            node.text = original

    def test_one_return_code_cannot_hide_an_incomplete_neighbor(self):
        function = ET.fromstring(CONTRACT)
        codes = self.add_return_codes(function.find("detaileddescription"))
        item = codes.findall("parameteritem")[-1]
        label = item.find("parameternamelist/parametername")
        label.text = None
        ET.SubElement(label, "ref").text = "ZERO"
        api_docs.check_function(function)
        for tag in ("parameternamelist", "parameterdescription"):
            child = item.find(tag)
            item.remove(child)
            with self.subTest(tag=tag), self.assertRaisesRegex(ValueError, "return value"):
                api_docs.check_function(function)
            item.append(child)
        label.clear()
        with self.assertRaisesRegex(ValueError, "return value"):
            api_docs.check_function(function)

    def test_empty_return_code_list_cannot_borrow_a_general_description(self):
        function = ET.fromstring(CONTRACT)
        ET.SubElement(function.find("detaileddescription"), "parameterlist", kind="retval")
        with self.assertRaisesRegex(ValueError, "return value"):
            api_docs.check_function(function)

    def test_parameter_names(self):
        for value in ("output", "", "fd</parametername><parametername>fd"):
            with self.subTest(name=value), self.assertRaisesRegex(ValueError, "parameters"):
                api_docs.check_function(
                    ET.fromstring(
                        CONTRACT.replace(">fd</parametername>", f">{value}</parametername>")
                    )
                )

    def test_header_inventory_distinguishes_callbacks_and_inline_functions(self):
        with tempfile.TemporaryDirectory() as directory:
            header = Path(directory) / "notifications.h"
            header.write_bytes(
                b"typedef int (*Resolver)(int);\n"
                b"void (*sink)(int), update(void);\n"
                b"const char **names(void), *label(void);\n"
                b"static inline int ready(int n) { return n > 0; }\n"
            )
            parser = api_docs.c_metrics.new_parser()
            self.assertEqual(
                api_docs.declared_signatures(parser, header),
                {
                    "update": api_docs.Signature((), True),
                    "names": api_docs.Signature((), False),
                    "label": api_docs.Signature((), False),
                    "ready": api_docs.Signature(("n",), False),
                },
            )

    def test_broken_header_must_not_publish_a_partial_inventory(self):
        with tempfile.TemporaryDirectory() as directory:
            header = Path(directory) / "broken.h"
            parser = api_docs.c_metrics.new_parser()
            for suffix in (b"int partial(", b"int partial(void)"):
                with self.subTest(suffix=suffix):
                    header.write_bytes(b"int saved(void);\n" + suffix)
                    with self.assertRaisesRegex(ValueError, "cannot establish"):
                        api_docs.declared_signatures(parser, header)

    def test_disappearing_prototype(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "html").mkdir()
            (root / "xml").mkdir()
            function = ET.fromstring(CONTRACT)
            function.set("id", "api_1write")
            document = ET.Element("root")
            document.append(function)
            ET.ElementTree(document).write(root / "xml/api.xml", encoding="utf-8")
            expected = {"write_row": api_docs.Signature(("fd",), False)}
            with self.assertRaisesRegex(ValueError, "HTML"):
                api_docs.check_file(root, "api", expected, set())
            page = root / "html/api.html"
            page.write_text("<html></html>", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "HTML target for write_row"):
                api_docs.check_file(root, "api", expected, set())
            page.write_text('<a id="write"></a>', encoding="utf-8")
            api_docs.check_file(root, "api", expected, set())
            header = root / "api.h"
            header.write_text("int write_row(int fd);\nvoid close_file(void);\n", encoding="utf-8")
            signatures = api_docs.declared_signatures(api_docs.c_metrics.new_parser(), header)
            with self.assertRaisesRegex(ValueError, "close_file"):
                api_docs.check_file(root, "api", signatures, set())

    def test_html_destinations_use_the_matching_page_and_fragment(self):
        function = ET.fromstring(CONTRACT)
        function.set("id", "api_1anchor")
        with tempfile.TemporaryDirectory() as directory:
            page = Path(directory) / "api.html"
            for content in ('<a name="anchor"></a>', '<h2 id="anchor">Name</h2>'):
                page.write_text(content, encoding="utf-8")
                api_docs.check_html_targets(page, "api", [function])
                with self.assertRaisesRegex(ValueError, "HTML target"):
                    api_docs.check_html_targets(page, "other", [function])

    def test_html_fragment_mentions_are_not_destinations(self):
        function = ET.fromstring(CONTRACT)
        function.set("id", "api_1anchor")
        with tempfile.TemporaryDirectory() as directory:
            page = Path(directory) / "api.html"
            for content in (
                '<a href="#anchor">write_row</a>',
                '<a id="r_anchor"></a>',
                '<input name="anchor">',
                '<!-- <a id="anchor"></a> -->',
                '<script>const s = \'<a id="anchor"></a>\';</script>',
            ):
                page.write_text(content, encoding="utf-8")
                with (
                    self.subTest(content=content),
                    self.assertRaisesRegex(ValueError, "HTML target"),
                ):
                    api_docs.check_html_targets(page, "api", [function])

    def test_links_must_resolve(self):
        section = ET.fromstring('<simplesect kind="see"><para>close_file</para></simplesect>')
        with self.assertRaisesRegex(ValueError, "reference"):
            api_docs.check_links([section], {"target"})
        ET.SubElement(section.find("para"), "ref", refid="target").text = "close_file"
        with self.assertRaisesRegex(ValueError, "reference"):
            api_docs.check_links([section], {"other"})
        api_docs.check_links([section], {"target"})

    def test_compaction_graph_requires_direct_calls_by_label(self):
        # Graphviz uses local IDs for edges and may wrap a label into several text nodes.
        nodes = """
        <g class="node"><title>Node1</title><text>members_compact</text></g>
        <g class="node"><title>Node2</title><text>snapshot_account</text></g>
        <g class="node"><title>Node3</title><text>snapshot_member_state</text></g>
        <g class="node"><title>Node4</title><a><text>member_journal_</text>
        <text>write_row</text></a></g>
        """
        with tempfile.TemporaryDirectory() as directory:
            html = Path(directory)
            page = html / "members_8h_hash_cgraph.svg"
            for last in ("Node4->Node1", "Node2->Node4", "Node1->missing", "Node1->Node4"):
                edges = ("Node1->Node1", "Node1->Node2", "Node1->Node3", last)
                links = "".join(f'<g class="edge"><title>{edge}</title></g>' for edge in edges)
                page.write_text(
                    f'<svg xmlns="http://www.w3.org/2000/svg">{nodes}{links}</svg>',
                    encoding="utf-8",
                )
                expected = (
                    nullcontext()
                    if last == "Node1->Node4"
                    else self.assertRaisesRegex(ValueError, "graph")
                )
                with self.subTest(last=last), expected:
                    api_docs.check_graph(html)

    def test_graph_needs_compaction_path_in_one_diagram(self):
        with tempfile.TemporaryDirectory() as directory:
            html = Path(directory)
            with self.assertRaisesRegex(ValueError, "graph"):
                api_docs.check_graph(html)
            nodes = "".join(
                f'<g class="node"><title>{name}</title><text>{name}</text></g>'
                for name in sorted(api_docs.COMPACTION)
            )
            edges = [
                f'<g class="edge"><title>members_compact-&gt;{name}</title></g>'
                for name in sorted(api_docs.COMPACTION - {"members_compact"})
            ]
            for index, subset in enumerate(([], edges[:1], edges[1:], edges)):
                (html / f"{index}_cgraph.svg").write_text(
                    f'<svg xmlns="http://www.w3.org/2000/svg">{nodes}{"".join(subset)}</svg>',
                    encoding="utf-8",
                )
                if index < 3:
                    with self.assertRaisesRegex(ValueError, "graph"):
                        api_docs.check_graph(html)
            api_docs.check_graph(html)


if __name__ == "__main__":
    unittest.main()
