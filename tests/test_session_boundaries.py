"""Architecture checks supplement executable Session regressions; no OS contacts."""

from functools import lru_cache
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]


def code(text):
    return re.sub(r'/\*[\s\S]*?\*/|//[^\n]*|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'', ' ', text)


SRC = ROOT / 'src'
# The queue implementation and the persistence interfaces sit behind the
# operation port. A presentation header must not re-export their declarations.
PRIVATE_HEADERS = {
    'board.h',
    'board_request.h',
    'board_mail.h',
    'board_mail_pages.h',
    'board_article.h',
    'board_article_pages.h',
    'board_traversal.h',
    'board_subscriptions.h',
    'board_member.h',
    'board_member_pages.h',
    'board_authentication.h',
    'board_chat.h',
    'board_vault.h',
    'board_conference.h',
    'board_worker.h',
    'board_dispatch.h',
    'board_record.h',
    'board_thread.h',
    'board_journal.h',
    'board_index.h',
    'board_store.h',
    'storage_health.h',
    'member_display_name.h',
    'group_epoch_internal.h',
    'board_access.h',
    'board_moves.h',
    'board_management.h',
    'members.h',
    'member_startup.h',
    'runtime_limit_config.h',
    'member_index.h',
    'member_journal.h',
    'member_record.h',
    'catalog.h',
    'vault.h',
    'vault_index.h',
    'vault_lookup.h',
    'vault_destination.h',
    'vault_descriptor.h',
    'vault_live.h',
    'vault_filter.h',
    'vault_policy.h',
    'vault_access.h',
    'vault_board_view.h',
    'vault_files.h',
    'vault_payload.h',
    'vault_staging.h',
    'vault_disk_usage.h',
    'vault_catalog.h',
    'vault_file_state.h',
    'vault_record.h',
    'userlog.h',
    'userlog_read.h',
    'activity.h',
    'db_index.h',
    'storage_sqlite.h',
    'journal_io.h',
    'sqlite3.h',
    'vault_bridge.h',
    'vault_reply.h',
    'store_limits.h',
} | {p.name for pattern in ('*_repository.h', '*_store.h') for p in SRC.glob(pattern)}
LIFECYCLE = {'session.c', 'session_ui.c'}
# The publication test includes vault.c directly but still links these file helpers.
VAULT_FILE_TARGETS = (
    'runtime',
    'test-adapters',
    'vaultctl',
    'test-vault-core',
    'test-upload-core',
    'test-vault-publication',
)


def tokens(text):
    """Normalize C token spacing only. Never apply to terminal output or literals."""
    words = re.findall(r"\w+|->|==|!=|[^\s]", code(text))
    return " ".join(words)


def included_headers(text, quoted_only=False):
    opening = '"' if quoted_only else '["<]'
    names = re.findall(r'^\s*#\s*include\s*' + opening + r'([^>"]+)[>"]', text, re.M)
    return [Path(name).as_posix() for name in names]


@lru_cache(maxsize=None)
def includes(path):
    return included_headers(path.read_text(encoding="utf-8"))


def reachable(unit):
    paths, pending = {}, [(unit.name,)]
    while pending:
        route = pending.pop()
        for name in includes(SRC / route[-1]):
            if name not in paths:
                paths[name] = route + (name,)
                if (SRC / name).is_file():
                    pending.append(paths[name])
    return paths


def make_lines():
    """Join continued source lists, prerequisites and recipes before checking words."""
    make = (ROOT / "Makefile").read_text(encoding="utf-8")
    return re.sub(r"\\\n[ \t]*", " ", make).splitlines()


def source_names(variable):
    """Read one ordinary Makefile list, never evaluate a make expression."""
    pattern = re.compile(rf"^{re.escape(variable)}\s*([:+?!]*=)\s*(.*)$")
    lists = [
        match[2].split() if match[1] == "=" else []
        for line in make_lines()
        if (match := pattern.match(line.split("#", 1)[0]))
    ]
    if len(lists) != 1 or not lists[0]:
        raise AssertionError(f"Expected one nonempty {variable} assignment")
    return lists[0]


def session_units():
    return [ROOT / name for name in source_names('SESSION_SOURCES')]


def vault_inputs(words):
    marker = '$(VAULT_SOURCES)'
    if marker not in words:
        return words
    sources = source_names('VAULT_SOURCES')
    return [name for word in words for name in (sources if word == marker else [word])]


def runtime_units():
    return [SRC / 'runtime.c', *sorted(SRC.glob('runtime_*.c'))]


def recipe_words(target):
    for line in make_lines():
        if not line.startswith("\t"):
            continue
        words = line.split("#", 1)[0].split()
        if words and words[0] == "$(CC)" and ("-o", target) in zip(words, words[1:]):
            return words
    raise AssertionError(f"Missing compile recipe for {target}")


def compile_recipe(target):
    return vault_inputs(recipe_words(target))


class SessionBoundaries(unittest.TestCase):
    def test_all_adapters_are_separate_build_inputs(self):
        sources = [path.relative_to(ROOT).as_posix() for path in session_units()]
        expected = (
            {'src/session.c'}
            | {
                p.relative_to(ROOT).as_posix()
                for p in SRC.glob('session_*.c')
                if not p.name.endswith('_core.c')
            }
            | {
                p.relative_to(ROOT).as_posix()
                for p in SRC.glob('*_input.c')
                if p.name
                != 'classic_input.c'  # transport-independent helper also used in policy tests
            }
        )
        self.assertEqual(set(sources), expected)
        self.assertEqual(len(sources), len(set(sources)))
        for target in ('runtime', 'test-adapters'):
            prerequisites = [
                line.split("#", 1)[0].partition(":")[2].split()
                for line in make_lines()
                if re.match(rf"^{re.escape(target)}\s*:", line)
            ]
            self.assertTrue(any("$(SESSION_SOURCES)" in rule for rule in prerequisites), target)
            self.assertIn("$(SESSION_SOURCES)", compile_recipe(target))
        for name in sources:
            text = (ROOT / name).read_text(encoding='utf-8')
            self.assertFalse(re.search(r'^\s*#\s*include\s+"[^"]+\.(?:c|inc)"', text, re.M), name)

    def test_adapter_include_graph_and_calls_stay_above_storage(self):
        # Match actual declared names too: a local forward declaration must not
        # silently evade the header check. Includes and symbols are independent.
        private = set()
        for name in PRIVATE_HEADERS:
            header = SRC / name
            if header.is_file():
                private.update(
                    re.findall(
                        r'^\s*(?:[A-Za-z_]\w*\s+)+(?:\*\s*)?([a-z]\w*)\s*\([^(){};]*\)\s*;',
                        code(header.read_text(encoding='utf-8')),
                        re.M,
                    )
                )
        private.difference_update({'if', 'while', 'for', 'sizeof', 'return'})
        for unit in session_units():
            routes = reachable(unit)
            allowed_headers = {'board.h'} if unit.name in LIFECYCLE else set()
            for name in PRIVATE_HEADERS.intersection(routes) - allowed_headers:
                self.fail(' -> '.join(routes[name]))
            allowed_calls = {
                'session.c': {'board_submit', 'board_conference_session'},
                'session_ui.c': {'board_conference_session'},
            }.get(unit.name, set())
            body = code(unit.read_text(encoding='utf-8'))
            calls = set(re.findall(r'\b\w+\b', body))
            disallowed = (private & calls) - allowed_calls
            self.assertFalse(disallowed, (unit.name, sorted(disallowed)))
            self.assertNotRegex(body, r'\bsqlite3_\w+\b', unit.name)
            if unit.name not in LIFECYCLE:
                self.assertNotRegex(body, r'\bchat_(?:register|admin)\s*\(', unit.name)

    def test_domain_headers_and_cores_do_not_import_adapter_internals(self):
        for p in sorted(SRC.glob('*_core.[ch]')):
            routes = reachable(p)
            for name, route in routes.items():
                adapter = name.startswith('session_') and name.endswith('.h')
                adapter = adapter and name not in ('session_core.h', 'session_policy_core.h')
                if adapter or name in (
                    'ui.h',
                    'session.h',
                    'messages.h',
                    'board_request.h',
                    'board_mail.h',
                    'board_mail_pages.h',
                    'board_article.h',
                    'board_article_pages.h',
                    'board_traversal.h',
                    'board_subscriptions.h',
                    'board_member.h',
                    'board_member_pages.h',
                    'board_authentication.h',
                    'board_chat.h',
                    'board_vault.h',
                    'board_conference.h',
                    'board_worker.h',
                    'board_dispatch.h',
                    'board_record.h',
                    'board_thread.h',
                    'board_journal.h',
                    'board_index.h',
                    'board_store.h',
                    'board_access.h',
                    'board_moves.h',
                    'board_management.h',
                ):
                    self.fail(' -> '.join(route))

    def test_display_renderer_cannot_reach_application_interfaces(self):
        renderers = {path.name for path in SRC.glob('display_*.c')}
        renderers.update(path.name for path in SRC.glob('ui_*.c'))
        renderers.add('ui.c')
        self.assertTrue({'display_resources.c', 'display_template.c'} <= renderers)
        for filename in sorted(renderers):
            routes = reachable(SRC / filename)
            forbidden = PRIVATE_HEADERS | {
                name for name in routes if name.startswith(('session', 'operation'))
            }
            self.assertFalse(forbidden.intersection(routes), (filename, routes))

    def test_private_interface_stays_inside_adapters(self):
        for p in (ROOT / 'src').glob('*'):
            if p.suffix not in ('.h', '.c', '.inc'):
                continue
            text = p.read_text(encoding='utf-8')
            if "session_internal.h" in included_headers(text):
                self.assertTrue(
                    p.name == 'session.c'
                    or (p.name.startswith('session_') and not p.name.endswith('_core.c')),
                    p.name,
                )
            if p.name != 'session.c' and (p.name.startswith('session_') and p.suffix == '.c'):
                self.assertNotRegex(code(text), r'\bboard_submit\s*\(')
        self.assertNotIn('session_internal', (ROOT / 'src/session.h').read_text(encoding='utf-8'))

    def test_core_policy_has_no_adapter_or_io_dependencies(self):
        # The shared mode numbers are a leaf contract. Check the entire include
        # set so neither they nor the policy can introduce adapter or I/O headers.
        dependencies = {
            'session_policy_core.c': {'session_policy_core.h', 'string.h'},
            'session_policy_core.h': {'stddef.h'},
        }
        # The historical formatting fixture predates the shared mode contract.
        if (ROOT / 'src' / 'transfer_mode.h').is_file():
            dependencies['session_policy_core.c'].add('transfer_mode.h')
            dependencies['transfer_mode.h'] = set()
        if (ROOT / 'src' / 'transfer_protocol.h').is_file():
            dependencies['session_policy_core.h'].add('transfer_protocol.h')
            dependencies['transfer_protocol.h'] = {'stddef.h'}
        for name, allowed in dependencies.items():
            text = (ROOT / 'src' / name).read_text(encoding='utf-8')
            self.assertTrue(set(included_headers(text)) <= allowed, name)
            self.assertNotRegex(
                code(text),
                r'\b(?:Session|BoardRequest|Ui|socket|connect|fopen|sqlite3_open|board_submit)\b',
            )

    def test_control_effects_do_not_parse_display_payload(self):
        for p in (ROOT / 'src').glob('session*.c'):
            text = p.read_text(encoding='utf-8')
            self.assertNotRegex(
                tokens(text),
                r"\b(?:strn?cmp|strstr|sscanf|check_traversal_response|list_continuation_parse|"
                r"batch_response_ids|vault_children_response) \([^;]*\bcompletion -> text\b",
                p.name,
            )

    def test_operation_boundary_is_ui_independent(self):
        for name in ('session_core.h', 'session_core.c'):
            text = (ROOT / 'src' / name).read_text(encoding='utf-8')
            self.assertFalse(
                {"ui.h", "session.h", "session_state.h", "session_internal.h"}.intersection(
                    included_headers(text)
                )
            )
            self.assertNotRegex(
                code(text), r'\b(?:Session|Ui|ui_format|session_line|board_submit)\b'
            )
        text = (ROOT / 'src/session.h').read_text(encoding='utf-8')
        self.assertIn(tokens("SessionCore core;"), tokens(text))
        self.assertNotIn('session_state.h', text)
        self.assertNotIn(tokens("SessionAuth auth;"), tokens(text))
        self.assertNotIn(tokens("SessionEditor editor;"), tokens(text))
        self.assertIn(tokens("SessionUiBinding ui_binding;"), tokens(text))
        state = (ROOT / 'src/session_state.h').read_text(encoding='utf-8')
        self.assertIn(tokens("SessionAuth auth;"), tokens(state))
        self.assertIn(tokens("SessionEditor editor;"), tokens(state))
        self.assertNotIn('union', code(text))

    def test_core_contract_does_not_expose_worker_lifecycle(self):
        header = (ROOT / 'src/session_core.h').read_text(encoding='utf-8')
        self.assertNotIn("board.h", included_headers(header))
        self.assertIn("operation.h", included_headers(header))
        contract = (ROOT / 'src/operation.h').read_text(encoding='utf-8')
        self.assertNotRegex(code(contract), r'\bboard_(?:start|stop|submit|poll)\b')
        for p in (ROOT / 'src').glob('session*.c'):
            if p.name == 'session_core.c':
                continue
            text = code(p.read_text(encoding='utf-8'))
            self.assertNotRegex(
                text,
                r"->\s*core\s*\.\s*(?:user|user_epoch|board|current|member_level|admin|sigop|pending)"
                r"\s*=(?!=)",
                p.name,
            )
            self.assertNotRegex(
                text, r"->\s*core\s*\.\s*(?:board_grants|vault_grants)\s*\[[^]]+\]\s*=(?!=)", p.name
            )

    def test_adapters_only_restore_accepted_mail_preferences(self):
        writers = {'session_core_mail_notify', 'session_mail_notify', 'session_mail_notify_result'}
        # The archived runtime predates Core acceptance. Match both guarded
        # deliveries exactly, even after formatting. Extra writers still fail.
        archived = {}
        if not (SRC / 'runtime_site.c').exists():
            core = tokens((SRC / 'session_core.h').read_text(encoding='utf-8'))
            self.assertNotIn('session_core_mail_notify', core)
            delivery = (
                'session_mail_notify ( s , completion -> mail_notify_user , '
                'completion -> mail_notify_deny , completion -> mail_notify_revision ) ;'
            )
            archived = {
                'session_auth.c': 'if ( completion -> auth > 0 ) ' + delivery,
                'session_results.c': 'if ( completion -> mail_notify_user ) ' + delivery,
            }
        for unit in session_units():
            if unit.name in {'session_core.c', 'session_ui.c'}:
                continue
            body = code(unit.read_text(encoding='utf-8'))
            if unit.name in archived:
                expected = archived.pop(unit.name)
                body = tokens(body)
                self.assertEqual(body.count(expected), 1, unit.name)
                body = body.replace(expected, '', 1)
            self.assertFalse(writers.intersection(re.findall(r'\b\w+\b', body)), unit.name)
            self.assertNotRegex(
                body, r'->\s*core\s*\.\s*mail_notify_(?:deny|revision)\s*=(?!=)', unit.name
            )
        self.assertFalse(archived, 'missing historical mail delivery unit')

    def test_ui_result_dispatch_is_after_core_receive(self):
        source = tokens((SRC / "session_ui.c").read_text(encoding="utf-8"))
        dispatcher = source.split("void session_result (", 1)[1].split(
            "void session_impl_emit (", 1
        )[0]
        self.assertLess(
            dispatcher.index("session_core_matches"), dispatcher.index("-> keep_position")
        )
        self.assertLess(
            dispatcher.index("session_core_receive"), dispatcher.index("-> result ( s ,")
        )
        for p in (ROOT / 'src').glob('session*.c'):
            if p.name in ('session_core.c', 'session_ui.c'):
                continue
            self.assertNotRegex(
                code(p.read_text(encoding='utf-8')),
                r'\bsession_core_(?:complete|complete_mode|receive)\s*\(',
                p.name,
            )
        session = (ROOT / 'src/session.c').read_text(encoding='utf-8')
        self.assertIn(tokens("s->ui_binding.active->line(s,line,size)"), tokens(session))
        self.assertNotIn('session_impl_normalize_command', session)
        self.assertIn("tests/test_session_ui.c", compile_recipe("test-adapters"))

    def test_runtime_sockets_do_not_depend_on_sessions_or_storage(self):
        source = SRC / 'runtime_socket.c'
        runtime = tokens((SRC / 'runtime.c').read_text(encoding='utf-8'))
        if not (SRC / 'runtime_options.c').exists():  # Archived quality baseline.
            self.assertIn('TCP_NODELAY', runtime)
            return
        self.assertEqual(compile_recipe('runtime').count('src/runtime_socket.c'), 1)
        local = {name for name in reachable(source) if (SRC / name).is_file()}
        self.assertEqual(local, {'runtime_socket.h'})
        self.assertEqual(runtime.count('runtime_socket_startup ('), 1)
        self.assertEqual(runtime.count('runtime_socket_cleanup ('), 1)
        # The process that started socket I/O owns cleanup, even when address
        # validation or service setup fails before the event loop can start.
        main = runtime.split('int main (', 1)[1]
        failed = tokens('if (!runtime_socket_startup()) { return 1; }')
        self.assertIn(failed, main)
        live, cleanup, after = main.split(failed, 1)[1].partition('runtime_socket_cleanup (')
        self.assertTrue(cleanup)
        self.assertLess(live.index('runtime_socket_endpoint ('), live.index('serve ('))
        self.assertNotRegex(live, r'\b(?:return|goto|exit)\b')
        self.assertEqual(live.count('{'), live.count('}'))
        self.assertIn('return ', after)
        self.assertNotRegex(runtime, r'\b(?:WSAStartup|WSACleanup|runtime_socket_retryable) \(')
        self.assertIn('runtime_socket_prepare_peer (', runtime)
        self.assertIn('runtime_socket_listen (', runtime)
        self.assertIn('runtime_socket_accept (', runtime)
        self.assertIn('runtime_socket_format_peer (', runtime)
        self.assertEqual(runtime.count('runtime_socket_endpoint ('), 2)
        self.assertNotRegex(runtime, r'\b(?:setsockopt|send|recv|bind|listen|accept) \(')
        self.assertNotRegex(runtime, r'\b(?:inet_pton|inet_ntop|htons|ntohs) \(')

    def test_runtime_build_tracks_all_runtime_units(self):
        linked = [
            word
            for word in compile_recipe('runtime')
            if word.startswith('src/runtime') and word.endswith('.c')
        ]
        self.assertCountEqual(linked, [f'src/{p.name}' for p in runtime_units()])

    def test_runtime_deadline_policy_has_one_owner(self):
        # Follow references as well as calls, including callbacks in headers.
        policy = {
            'connection_time_check',
            'connection_busy_activity',
            'connection_idle_check',
            'connection_idle_drained',
        }
        if (SRC / 'runtime_watch.c').exists():
            owner = SRC / 'runtime_deadlines.c'
            policy.add('connection_idle_needs_state')
        else:
            owner = SRC / 'runtime.c'  # Archived single-unit runtime.
        paths = [*runtime_units(), *sorted(SRC.glob('runtime_*.h'))]
        self.assertIn(owner, paths)
        for path in paths:
            words = tokens(path.read_text(encoding='utf-8')).split()
            self.assertEqual(policy.intersection(words), policy if path == owner else set(), path)

        # Clock decisions receive data, never a session or a transport handle.
        for header, route in reachable(SRC / 'connection_core.c').items():
            self.assertFalse(header.startswith(('session', 'runtime', 'terminal', 'ui_')), route)
            self.assertNotIn(header, {'ui.h', 'ssh_transport.h', 'telnet.h'}, route)
            self.assertNotIn(header, PRIVATE_HEADERS, route)

    def check_runtime_helpers(self):
        for name in (
            'runtime_peers.c',
            'runtime_poll.c',
            'runtime_io.c',
            'runtime_transfer.c',
            'runtime_report.c',
            'runtime_effects.c',
            'runtime_stream.c',
            'runtime_door.c',
            'runtime_zmodem.c',
            'runtime_deadlines.c',
            'runtime_watch.c',
            'runtime_interactive.c',
            'runtime_channel.c',
            'runtime_services.c',
        ):
            self.assertEqual(compile_recipe('runtime').count('src/' + name), 1)
            self.assertFalse(PRIVATE_HEADERS.intersection(reachable(SRC / name)), name)
            source = tokens((SRC / name).read_text(encoding='utf-8'))
            self.assertNotRegex(
                source,
                r'\b(?:board_submit|board_poll|session_submit\w*|session_result|runtime_socket_close) \(',
                name,
            )
        self.assertEqual(compile_recipe('test-runtime-zmodem').count('src/runtime_zmodem.c'), 1)
        self.assertEqual(compile_recipe('test-runtime-watch').count('src/runtime_watch.c'), 1)

    def check_session_watch(self, loop):
        self.assertEqual(loop.count('runtime_watch_session ('), 1)
        watch = tokens((SRC / 'runtime_watch.c').read_text(encoding='utf-8'))
        for name in (
            'runtime_check_session_time',
            'runtime_check_idle_time',
            'runtime_channel_prepare',
            'runtime_door_advance',
            'runtime_zmodem_advance',
            'runtime_interactive_advance',
            'runtime_io_poll_plan',
            'runtime_channel_interests',
        ):
            self.assertEqual(watch.count(name + ' ('), 1, name)
            self.assertNotIn(name + ' (', loop)
        self.assertEqual(watch.count('runtime_records_update ('), 2)
        self.assertNotRegex(
            watch,
            r'\b(?:runtime_peers_release|runtime_connection_dispose|runtime_queue_drain|runtime_poll_wait) \(',
        )
        self.assertNotIn('zhost_submitted (', watch)
        self.assertNotIn('connection_time_check (', watch)
        self.assertNotIn('connection_idle_check (', watch)

    def test_runtime_slot_and_stream_helpers_do_not_dispatch_operations(self):
        loop = tokens((SRC / 'runtime.c').read_text(encoding='utf-8'))
        if not (SRC / 'runtime_peers.c').exists():  # Archived single-unit runtime.
            self.assertRegex(loop, r'\b(?:runtime_socket_accept|accept) \(')
            return
        self.check_runtime_helpers()
        self.check_session_watch(loop)
        self.assertNotIn('zhost_submitted (', loop)
        self.assertEqual(
            compile_recipe('test-runtime-deadlines').count('src/runtime_deadlines.c'), 1
        )
        self.assertNotIn('connection_time_check (', loop)
        self.assertNotIn('connection_idle_check (', loop)
        self.assertNotIn('peers . slots', loop)
        self.assertNotIn('session.h', reachable(SRC / 'runtime_io.c'))
        self.assertNotIn('session.h', reachable(SRC / 'runtime_poll.c'))
        self.assertNotIn('runtime_socket.h', reachable(SRC / 'runtime_transfer.c'))

    def test_runtime_records_are_limited_to_journal_and_disconnect_operations(self):
        source = SRC / 'runtime_records.c'
        loop = tokens((SRC / 'runtime.c').read_text(encoding='utf-8'))
        if not source.exists():  # Archived entry point records the connection inline.
            self.assertIn('userlog_connect (', loop)
            return
        for target in ('runtime', 'test-runtime-records'):
            self.assertEqual(compile_recipe(target).count('src/runtime_records.c'), 1)
        self.assertFalse(PRIVATE_HEADERS.intersection(reachable(SRC / 'runtime_records.h')))
        self.assertEqual(
            PRIVATE_HEADERS.intersection(reachable(source)),
            {'board.h', 'userlog.h', 'userlog_read.h'},
        )
        records = tokens(source.read_text(encoding='utf-8'))
        self.assertEqual(
            set(re.findall(r'\b((?:userlog|board)_\w+) \(', records)),
            {
                'userlog_connect',
                'userlog_update',
                'userlog_maintain',
                'userlog_disconnect',
                'board_conference_session',
                'board_save_disconnect',
            },
        )
        self.assertNotRegex(
            records,
            r'\b(?:session_submit\w*|session_result|runtime_socket_close|runtime_peers_release) \(',
        )
        self.assertNotRegex(loop, r'\buserlog_(?:connect|update|maintain|disconnect) \(')
        self.assertNotIn('board_save_disconnect (', loop)

    def test_attached_session_owns_cleanup_without_access_to_worker_internals(self):
        source = SRC / 'runtime_lifecycle.c'
        loop = tokens((SRC / 'runtime.c').read_text(encoding='utf-8'))
        if not (SRC / 'runtime_peers.c').exists():  # Archived entry point owns the slot inline.
            self.assertIn('vault_worker_session (', loop)
            return
        for target in ('runtime', 'test-runtime-lifecycle'):
            self.assertEqual(compile_recipe(target).count('src/runtime_lifecycle.c'), 1)
        headers = reachable(source)
        self.assertFalse(PRIVATE_HEADERS.intersection(headers))
        self.assertNotIn('vault_worker.h', headers)
        lifecycle = tokens(source.read_text(encoding='utf-8'))
        self.assertEqual(
            re.findall(r'\bvault_worker_\w+ \(', lifecycle), ['vault_worker_session ('] * 2
        )
        self.assertNotRegex(
            lifecycle, r'\b(?:board_\w+|userlog_\w+|session_submit\w*|session_result) \('
        )
        self.assertEqual(lifecycle.count('runtime_socket_close ('), 1)
        self.assertEqual(lifecycle.count('runtime_peers_release ('), 1)
        self.assertNotIn('vault_worker_session (', loop)
        self.assertEqual(loop.count('runtime_connection_start ('), 1)
        self.assertEqual(loop.count('runtime_connection_dispose ('), 1)
        # All exits, including partial startup, must finalize the journal before
        # dismantling the connection. The loop only consumes the resulting status.
        for operation in ('runtime_records_start (', 'runtime_records_finish ('):
            self.assertNotIn(operation, loop)
            self.assertEqual(lifecycle.count(operation), 1)
        dispose = lifecycle.split('runtime_connection_dispose (', 1)[1]
        self.assertLess(
            dispose.index('runtime_records_finish ('), dispose.index('runtime_door_stop (')
        )

    def test_runtime_uses_one_worker_queue_and_one_delivery_path(self):
        if not (SRC / 'runtime_completion.c').exists():  # Archived monolithic runtime.
            loop = tokens((SRC / 'runtime.c').read_text(encoding='utf-8'))
            self.assertIn('board_poll (', loop)
            return
        calls = {}
        for path in runtime_units():
            body = tokens(path.read_text(encoding='utf-8'))
            for callback in re.findall(
                r'\b(board_completion_fd|board_completion_drain|board_poll|board_submit|'
                r'session_transfer_helper_request|runtime_complete_result) \(',
                body,
            ):
                if callback == 'runtime_complete_result' and path.name == 'runtime_completion.c':
                    continue  # Definition, checked separately from the sole caller.
                calls.setdefault(callback, []).append(path.name)
        owner = 'runtime_queue.c'
        self.assertEqual(
            calls,
            {
                'board_completion_fd': [owner],
                'board_completion_drain': [owner],
                'board_poll': [owner, owner],
                'board_submit': [owner],
                'session_transfer_helper_request': [owner],
                'runtime_complete_result': [owner],
            },
        )

    def test_transfer_request_routing_has_no_terminal_dependencies(self):
        if not (SRC / 'runtime_queue.c').is_file():
            # The archived runtime predates the shared helper entry point.
            interface = tokens((SRC / 'session_io.h').read_text(encoding='utf-8'))
            self.assertNotIn('session_transfer_helper_request', interface)
            return
        source = SRC / 'session_transfer_request.c'
        self.assertIn(source, session_units())
        forbidden = {'session_internal.h', 'session_rtbbs.h', 'session_display.h', 'menu.h'}
        self.assertFalse(forbidden.intersection(reachable(source)))
        body = tokens(source.read_text(encoding='utf-8'))
        for name in (
            'session_transfer_line',
            'session_transfer_mail_line',
            'session_transfer_block_line',
            'session_transfer_assign',
            'session_transfer_frame_request',
            'session_transfer_helper_request',
        ):
            self.assertRegex(body, rf'\b{name} \( [^;{{}}]+ \) \{{')
        self.assertNotRegex(
            body, r'\b(?:rtbbs|session_impl_\w+|session_display_\w+|session_submit\w*) \('
        )
        self.assertNotIn('-> presentation', body)

    def check_session_free_unit(self, source):
        self.assertIn(source, session_units())
        forbidden = {'session.h', 'session_internal.h', 'session_ui.h'}
        self.assertFalse(forbidden.intersection(reachable(source)))

    def test_web_update_frame_is_session_free(self):
        if not (SRC / 'runtime_queue.c').is_file():
            # The archived runtime predates the separate UPDATE decoder.
            self.assertNotIn(SRC / 'session_web_frame.c', session_units())
            return
        source = SRC / 'session_web_frame.c'
        self.check_session_free_unit(source)
        body = tokens(source.read_text(encoding='utf-8'))
        self.assertNotRegex(body, r'\b(?:rtbbs|session_impl_\w+|session_submit\w*) \(')
        caller = tokens((SRC / 'session_web_update.c').read_text(encoding='utf-8'))
        for name in ('session_web_frame_split', 'session_web_frame_decode'):
            self.assertEqual(caller.count(f'{name} ('), 1)

    def test_vault_request_preparation_is_shared_and_session_free(self):
        source = SRC / 'session_vault_request.c'
        if not (SRC / 'runtime_queue.c').is_file():
            # The archived runtime predates the shared vault request builder.
            self.assertNotIn(source, session_units())
            return
        self.check_session_free_unit(source)
        body = tokens(source.read_text(encoding='utf-8'))
        self.assertNotRegex(body, r'\b(?:rtbbs|session_impl_\w+|session_submit\w*) \(')
        for name in ('session_extended.c', 'session_vault.c', 'session_services.c'):
            caller = tokens((SRC / name).read_text(encoding='utf-8'))
            self.assertIn('session_vault_prepare_request (', caller, name)
        for name in ('session_menu.c', 'session_reading.c', 'session_web_request.c'):
            caller = tokens((SRC / name).read_text(encoding='utf-8'))
            self.assertIn('session_vault_children_request (', caller, name)
            self.assertNotIn('= VAULT_CMD_CHILDREN', caller, name)

    def test_batch_request_preparation_is_shared_and_session_free(self):
        if not (SRC / 'runtime_queue.c').is_file():
            # The archived pre-split runtime predates this shared interface.
            self.assertNotIn(SRC / 'session_batch_request.c', session_units())
            return
        source = SRC / 'session_batch_request.c'
        self.check_session_free_unit(source)
        for name in ('session_transfer.c', 'session_web_update.c'):
            body = tokens((SRC / name).read_text(encoding='utf-8'))
            self.assertIn('session_batch_start_copy (', body, name)
            self.assertNotIn('batch_copy_begin (', body, name)

    def test_worker_completion_cannot_submit_work_or_own_sockets(self):
        source = SRC / 'runtime_completion.c'
        loop = tokens((SRC / 'runtime.c').read_text(encoding='utf-8'))
        if not source.exists():  # The archived runtime handles replies inline.
            self.assertIn('session_result (', loop)
            return
        for target in ('runtime', 'test-runtime-effects'):
            self.assertEqual(compile_recipe(target).count('src/runtime_completion.c'), 1)
        self.assertFalse(PRIVATE_HEADERS.intersection(reachable(source)))
        dispatch = tokens(source.read_text(encoding='utf-8'))
        self.assertNotRegex(
            dispatch,
            r'\b(?:board_submit|board_poll|session_submit\w*|runtime_socket_close|runtime_peers_release) \(',
        )
        self.assertEqual(dispatch.count('session_result ('), 1)
        self.assertNotIn('session_result (', loop)
        queue = SRC / 'runtime_queue.c'
        for target in ('runtime', 'test-runtime-queue'):
            self.assertEqual(compile_recipe(target).count('src/runtime_queue.c'), 1)
        self.assertEqual(PRIVATE_HEADERS.intersection(reachable(queue)), {'board.h'})
        self.assertNotIn('board.h', reachable(SRC / 'runtime.c'))
        worker = tokens(queue.read_text(encoding='utf-8'))
        self.assertEqual(worker.count('runtime_complete_result ('), 1)
        self.assertNotRegex(
            worker,
            r'\b(?:session_submit\w*|session_result|runtime_socket_close|runtime_peers_release) \(',
        )
        self.assertNotIn('runtime_complete_result (', loop)
        watch = tokens((SRC / 'runtime_watch.c').read_text(encoding='utf-8'))
        self.assertEqual(watch.split().count('runtime_queue_route'), 1)
        self.assertNotIn('runtime_queue_route', loop)
        for name in ('runtime_queue_watch', 'runtime_queue_drain'):
            self.assertEqual(loop.split().count(name), 1)

    def test_runtime_member_and_history_access_is_scoped_by_role(self):
        if not (SRC / 'runtime_options.c').exists():  # Archived single-unit runtime.
            self.assertIn('members_keys_path (', tokens((SRC / 'runtime.c').read_text('utf-8')))
            return
        expected = {
            'runtime.c': {'members_keys_path', 'userlog_last_login'},
            'runtime_options.c': {
                'members_id_mode',
                'members_registration',
                'members_registration_form',
                'members_rtbbs_policy',
                'userlog_keep',
                'userlog_public',
            },
            'runtime_site.c': {
                'members_first_id',
                'members_id_format',
                'userlog_close',
                'userlog_open',
                'userlog_open_file',
            },
            'runtime_userlog.c': {
                'userlog_report',
                'userlog_session_page',
                'userlog_snapshot',
                'userlog_table',
            },
            'runtime_records.c': {
                'userlog_connect',
                'userlog_disconnect',
                'userlog_maintain',
                'userlog_update',
            },
        }
        for name in ('runtime.c', 'runtime_options.c', 'runtime_site.c'):
            headers = reachable(SRC / name)
            self.assertIn('member_startup.h', headers)
            self.assertNotIn('members.h', headers)
        for name in ('runtime.c', 'runtime_userlog.c'):
            headers = reachable(SRC / name)
            self.assertIn('userlog_read.h', headers)
            self.assertNotIn('userlog.h', headers)
        self.assertEqual(
            PRIVATE_HEADERS.intersection(reachable(SRC / 'runtime.c')),
            {'member_startup.h', 'userlog_read.h'},
        )
        # Include callback references and global settings, excluding field names.
        for source in runtime_units():
            body = tokens(source.read_text(encoding='utf-8'))
            names = re.findall(r'(?<!-> )(?<!\. )\b(?:members|userlog)_\w+\b', body)
            self.assertEqual(set(names), expected.get(source.name, set()), source.name)

    def test_quota_file_loading_is_confined_to_startup(self):
        reader = SRC / 'runtime_limits.h'
        site = SRC / 'runtime_site.c'
        if not site.exists():  # Archived runtime loaded limits from the shared header.
            self.assertIn('ln_limits_load', tokens(reader.read_text(encoding='utf-8')))
            return
        loader = 'runtime_limit_config.h'
        self.assertIn(loader, reachable(site))
        self.assertNotIn(loader, reachable(reader))
        self.assertEqual(compile_recipe('runtime').count('src/runtime_limit_config.c'), 1)
        self.assertNotRegex(
            tokens(reader.read_text(encoding='utf-8')), r'\b(?:ln_limits_load|setenv|_putenv_s)\b'
        )
        for path in [*runtime_units(), *session_units()]:
            if path.name not in {'runtime_site.c', 'runtime_limit_config.c'}:
                self.assertNotIn(loader, reachable(path), path)
                self.assertNotIn('ln_limits_load', tokens(path.read_text(encoding='utf-8')), path)

    def test_site_startup_does_not_own_listener_or_connection_state(self):
        runtime = SRC / 'runtime.c'
        site = SRC / 'runtime_site.c'
        if not site.exists():  # The archived baseline opened the board in main.
            self.assertIn('board_start_config (', tokens(runtime.read_text(encoding='utf-8')))
            return
        self.assertEqual(compile_recipe('runtime').count('src/runtime_site.c'), 1)
        self.assertNotIn('runtime_socket.h', reachable(site))
        loop_headers = reachable(runtime)
        self.assertNotIn('storage_sqlite.h', loop_headers)
        self.assertNotIn('vault_bridge.h', loop_headers)
        self.assertNotIn('runtime_display.h', loop_headers)
        loop = tokens(runtime.read_text(encoding='utf-8'))
        services = tokens(site.read_text(encoding='utf-8'))
        self.assertNotRegex(services, r'\b(?:peers|ConnectionCursor|ln_ssh_server)\b')
        for call in (
            'storage_init',
            'storage_init_structured',
            'board_start_config',
            'chat_log_open',
        ):
            self.assertIn(call + ' (', services)
            self.assertNotIn(call + ' (', loop)

    def test_runtime_and_dispatcher_cannot_access_rtbbs_state(self):
        runtime = [p.name for p in runtime_units()]
        if (SRC / 'runtime_options.c').exists():
            self.assertEqual(compile_recipe('runtime').count('src/runtime_options.c'), 1)
        if (SRC / 'runtime_presentation.c').exists():
            self.assertEqual(compile_recipe('runtime').count('src/runtime_presentation.c'), 1)
        if (SRC / 'runtime_userlog.c').exists():
            for target in ('runtime', 'test-userlog'):
                self.assertEqual(compile_recipe(target).count('src/runtime_userlog.c'), 1)
        if (SRC / 'runtime_display.c').exists():
            self.assertEqual(compile_recipe('runtime').count('src/runtime_display.c'), 1)
        if (SRC / 'runtime_peers.c').exists():
            # The loop and its connection helpers only need the common session contract.
            for name in (
                'runtime.c',
                'runtime_peers.c',
                'runtime_io.c',
                'runtime_channel.c',
                'runtime_poll.c',
            ):
                dependencies = reachable(SRC / name)
                for header in ('ui.h', 'vault.h', 'activity.h'):
                    self.assertNotIn(header, dependencies, dependencies.get(header))
        for name in runtime + ['session.c', 'session_ui.c']:
            text = code((ROOT / 'src' / name).read_text(encoding='utf-8'))
            self.assertNotRegex(text, r'\brtbbs(?:_const)?\s*\(', name)
            self.assertNotRegex(
                text,
                r'(?:->|\.)\s*(?:presentation|conversation|editor|reading|mail_state|files)\b',
                name,
            )
            self.assertNotRegex(text, r'\bui_(?:text|format|prompt)\s*\(', name)
        # Both registration and room entry use the common event router.
        for name in ('session_ui.c', 'session_chat.c'):
            text = (ROOT / 'src' / name).read_text(encoding='utf-8')
            self.assertNotIn(", session_impl_chat_event , s ,", tokens(text))
            self.assertIn("session_chat_event , s ,", tokens(text))

    def test_sqlite_tests_link_the_worker_repositories(self):
        # The historical baseline included the repositories in both targets.
        worker = reachable(SRC / 'board.c')
        for target, module in (
            ('catalog_group_store', 'catalog_group_store'),
            ('board_subscriptions', 'board_subscriptions'),
            ('board_feature_store', 'board_feature_store'),
            ('board_vs', 'board_vs'),
            ('board_vs', 'member_settings_store'),
            ('member_settings_store', 'member_settings_store'),
            ('member_settings_store', 'mmm_notes_store'),
        ):
            if not (SRC / (module + '.c')).is_file():
                continue
            recipe = compile_recipe('test-' + target.replace('_', '-'))
            self.assertEqual(recipe.count('src/' + module + '.c'), 1)
            test = includes(ROOT / f'tests/test_{target}.c')
            legacy = {
                'board_vs': 'vs_store.inc',
                'board_feature_store': 'features64.inc',
            }.get(module, module + '.inc')
            for name in (legacy, module + '.c'):
                self.assertNotIn(name, worker)
                self.assertNotIn(name, test)

    def test_traversal_requests_do_not_own_settings_sql(self):
        if not (SRC / 'board_subscriptions.c').exists():  # Before the worker split.
            return
        for name in ('board_traversal.c', 'board_wani.c', 'board_net_cock.c'):
            with self.subTest(source=name):
                source = SRC / name
                self.assertNotIn('board_feature_store.h', reachable(source))
                code = tokens(source.read_text(encoding='utf-8'))
                self.assertNotRegex(
                    code, r'\b(?:sqlite3_\w+|feature_(?:ready_)?stmt|feature_exec) \('
                )

    def test_vault_failure_lines_stay_in_worker_adapters(self):
        if not (SRC / 'board_mail.c').exists():  # The baseline predates the split.
            return
        for name, path in (
            ('vault_bridge.c', 'VAULT_REPLY_COMMAND'),
            ('vault_bridge.c', 'VAULT_REPLY_BINARY'),
            ('board_mail.c', 'VAULT_REPLY_MAIL_CONTROL'),
            ('transfer_line.c', 'VAULT_REPLY_TRANSFER'),
        ):
            source = SRC / name
            self.assertIn('vault_reply.h', reachable(source), name)
            body = tokens(source.read_text(encoding='utf-8'))
            self.assertRegex(body, rf'vault_error_line \( \w+ , {path} \)', name)
        if (SRC / 'runtime_queue.c').is_file():  # After the worker adapter split.
            adapter = SRC / 'download.c'
            self.assertIn('vault_reply.h', reachable(adapter))
            body = tokens(adapter.read_text(encoding='utf-8'))
            self.assertRegex(body, r'vault_error_line \( \w+ , VAULT_REPLY_TRANSFER \)')
        for name in ('mail_core.c', 'vault.c', 'vault_management_core.c', 'download_core.c'):
            self.assertNotIn('vault_reply.h', reachable(SRC / name), name)

    def test_vault_filters_are_independent_of_storage_and_sessions(self):
        source = SRC / 'vault_filter.c'
        if not source.exists():  # The quality baseline keeps matching inside vault.c.
            self.assertIn(
                'static int wildcard_part (', tokens((SRC / 'vault.c').read_text(encoding='utf-8'))
            )
            return
        for target in (
            'runtime',
            'test-adapters',
            'vaultctl',
            'test-vault-core',
            'test-upload-core',
        ):
            recipe = compile_recipe(target)
            self.assertEqual(recipe.count('src/vault.c'), 1, target)
            self.assertEqual(recipe.count('src/vault_filter.c'), 1, target)
        forbidden = PRIVATE_HEADERS - {'vault_filter.h'}
        self.assertTrue(
            set(reachable(source)).isdisjoint(
                forbidden | {'session_internal.h', 'db_index.h', 'storage_sqlite.h'}
            )
        )
        self.assertIn('vault_filter.h', reachable(SRC / 'vault_browse.c'))

    def test_member_field_rules_do_not_depend_on_profile_storage(self):
        source = SRC / 'member_fields.c'
        if not source.exists():  # Before the split, these validators lived in the store.
            store = tokens((SRC / 'profile_store.c').read_text(encoding='utf-8'))
            self.assertIn('int profile_text_valid (', store)
            return
        for target in ('runtime', 'test-adapters', 'test-member-core', 'test-member-fields'):
            self.assertEqual(compile_recipe(target).count('src/member_fields.c'), 1, target)
        headers = set(reachable(source))
        self.assertTrue(headers.isdisjoint(PRIVATE_HEADERS | {'session_internal.h'}))
        for module in ('member_fields.c', 'chat_core.c', 'vault_policy.c'):
            self.assertIn('utf8_plain.h', reachable(SRC / module))

    def test_vault_record_codec_is_independent_of_repository_and_sessions(self):
        source = SRC / 'vault_record.c'
        if not source.exists():  # The baseline decodes inside vault.c.
            vault = tokens((SRC / 'vault.c').read_text(encoding='utf-8'))
            self.assertIn('static int decode (', vault)
            return
        for target in (
            'runtime',
            'test-adapters',
            'vaultctl',
            'test-vault-core',
            'test-upload-core',
        ):
            self.assertEqual(compile_recipe(target).count('src/vault_record.c'), 1, target)
        headers = set(reachable(source))
        self.assertIn('record_bytes.h', headers)
        forbidden = PRIVATE_HEADERS - {'vault_record.h', 'vault_policy.h'}
        self.assertTrue(headers.isdisjoint(forbidden | {'session_internal.h'}))
        self.assertIn('vault_record.h', reachable(SRC / 'vault.c'))

    def test_note_commands_share_the_adapter_request_boundary(self):
        source = SRC / 'session_mmm_notes.c'
        if not source.exists():  # Earlier revisions parse these commands in session_mmm.c.
            self.assertIn(
                'case MMM_RETITLE :', tokens((SRC / 'session_mmm.c').read_text(encoding='utf-8'))
            )
            return
        self.assertEqual(list(session_units()).count(source), 1)
        for target in ('runtime', 'test-adapters'):
            self.assertEqual(compile_recipe(target).count('$(SESSION_SOURCES)'), 1, target)
            self.assertNotIn('src/session_mmm_notes.c', compile_recipe(target))
        self.assertTrue(set(reachable(source)).isdisjoint(PRIVATE_HEADERS))
        body = tokens(source.read_text(encoding='utf-8'))
        self.assertIn('mmm_scoped_request (', body)
        self.assertNotIn('board_submit (', body)

    def test_scan_cursor_uses_projected_boards_only(self):
        source = SRC / 'mmm_scan_cursor.c'
        if not source.exists():  # The baseline advances board positions in the adapter.
            self.assertIn(
                'scan_custom', tokens((SRC / 'session_mmm.c').read_text(encoding='utf-8'))
            )
            return
        for target in ('runtime', 'test-adapters', 'test-traversal-core'):
            self.assertEqual(compile_recipe(target).count('src/mmm_scan_cursor.c'), 1, target)
        headers = set(reachable(source))
        self.assertIn('mmm_notes.h', headers)
        self.assertTrue(headers.isdisjoint(PRIVATE_HEADERS))
        self.assertFalse(any(name.startswith('session') for name in headers))
        self.assertIn('mmm_scan_cursor.h', reachable(SRC / 'session_big_model.c'))

    def test_member_indexes_are_private_to_storage(self):
        source = SRC / 'member_index.c'
        store = tokens((SRC / 'members.c').read_text(encoding='utf-8'))
        if not source.exists():  # Original baseline owns the two indexes in members.c.
            self.assertIn('DbIndex account_db , seen_db', store)
            return
        for target in ('runtime', 'test-adapters', 'memberctl'):
            self.assertEqual(compile_recipe(target).count('src/member_index.c'), 1, target)
        allowed = {
            'member_index.h',
            'member_record.h',
            'db_index.h',
            'storage_sqlite.h',
            'sqlite3.h',
        }
        forbidden = (PRIVATE_HEADERS - allowed) | {'session_internal.h', 'session.h'}
        self.assertTrue(set(reachable(source)).isdisjoint(forbidden))
        self.assertNotIn('db_index.h', reachable(SRC / 'members.c'))
        self.assertNotIn('sqlite3_', store)
        self.assertIn('member_index_open (', store)

    def test_member_snapshot_stays_outside_live_updates(self):
        source = SRC / 'member_snapshot.c'
        store = tokens((SRC / 'members.c').read_text(encoding='utf-8'))
        if not source.exists():  # The fixed comparison tree predates this split.
            self.assertIn('int members_compact (', store)
            return
        for target in ('runtime', 'test-adapters', 'memberctl'):
            self.assertEqual(compile_recipe(target).count('src/member_snapshot.c'), 1, target)
        self.assertNotIn('members_compact (', store)
        snapshot = tokens(source.read_text(encoding='utf-8'))
        self.assertIn('int members_compact (', snapshot)
        self.assertIn('member_journal_write_row (', snapshot)
        for name in ('member_index_checkpoint', 'member_index_remember', 'members_close'):
            self.assertNotIn(name + ' (', snapshot)
        self.assertTrue(
            {'session.h', 'session_internal.h', 'db_index.h'}.isdisjoint(reachable(source))
        )

    def test_fixed_member_records_do_not_depend_on_the_live_store(self):
        source = SRC / 'member_record.c'
        if not source.exists():  # The baseline encodes these rows inside members.c.
            self.assertIn('members_mark (', tokens((SRC / 'members.c').read_text(encoding='utf-8')))
            return
        for target in ('runtime', 'test-adapters', 'memberctl', 'test-record-bytes'):
            self.assertEqual(compile_recipe(target).count('src/member_record.c'), 1, target)
        headers = set(reachable(source))
        self.assertIn('record_bytes.h', headers)
        self.assertTrue(
            headers.isdisjoint((PRIVATE_HEADERS - {'member_record.h'}) | {'session_internal.h'})
        )
        self.assertIn('member_record.h', reachable(SRC / 'members.c'))
        store = tokens((SRC / 'members.c').read_text(encoding='utf-8'))
        self.assertIn('member_record_seal (', store)
        self.assertIn('member_record_checked_key (', store)
        self.assertNotIn('record_fnv1a (', store)

    def test_vault_file_transitions_only_use_decoded_values(self):
        source = SRC / 'vault_file_state.c'
        if not source.exists():  # The quality baseline keeps file state inside vault.c.
            self.assertIn('FileState', tokens((SRC / 'vault.c').read_text(encoding='utf-8')))
            return
        for target in VAULT_FILE_TARGETS:
            self.assertEqual(compile_recipe(target).count('src/vault_file_state.c'), 1, target)
        forbidden = PRIVATE_HEADERS - {'vault_file_state.h', 'vault_policy.h'}
        self.assertTrue(set(reachable(source)).isdisjoint(forbidden | {'session_internal.h'}))
        self.assertIn('vault_file_state.h', reachable(SRC / 'vault.c'))

    def test_vault_file_selection_has_no_session_or_catalog_dependency(self):
        source = SRC / 'vault_files.c'
        if not source.exists():  # The baseline selects files inside the journal.
            self.assertIn(
                'static int regular_open (', tokens((SRC / 'vault.c').read_text(encoding='utf-8'))
            )
            return
        for target in VAULT_FILE_TARGETS:
            self.assertEqual(compile_recipe(target).count('src/vault_files.c'), 1, target)
        allowed = {'vault_files.h', 'vault_descriptor.h', 'storage_sqlite.h'}
        forbidden = (PRIVATE_HEADERS - allowed) | {'session_internal.h', 'session.h'}
        self.assertTrue(set(reachable(source)).isdisjoint(forbidden))
        self.assertIn('vault_files.h', reachable(SRC / 'vault.c'))

    def test_vault_descriptor_operations_stay_in_storage(self):
        if not (SRC / 'vault_files.c').exists():  # Historical quality baseline.
            self.assertIn('CLOSE (', tokens((SRC / 'vault.c').read_text(encoding='utf-8')))
            return
        descriptor = SRC / 'vault_descriptor.h'
        self.assertEqual(set(reachable(descriptor)) & PRIVATE_HEADERS, {'storage_sqlite.h'})
        self.assertNotIn(descriptor.name, reachable(SRC / 'vault.h'))
        self.assertNotIn(descriptor.name, reachable(SRC / 'vault_payload.c'))
        for name in source_names('VAULT_SOURCES'):
            source = ROOT / name
            body = tokens(source.read_text(encoding='utf-8'))
            self.assertNotRegex(
                body, r'\b(?:_close|_commit|storage_close|storage_sync|close|fsync)\b'
            )
            if re.search(r'\bvault_(?:close|sync)_fd \(', body):
                self.assertIn(descriptor.name, includes(source))

    def test_vault_builds_match_fault_injection_units(self):
        reference = compile_recipe('test-vault-core')
        if not (SRC / 'vault_files.c').exists():  # Historical quality baseline.
            self.assertEqual(reference.count('src/vault.c'), 1)
            return
        # Fault injection must substitute included units, not also link them.
        faults = ROOT / 'tests' / 'test_vault_publication.c'
        injected = [name.removeprefix('../') for name in includes(faults) if name.endswith('.c')]
        linked = [
            name
            for name in compile_recipe('test-vault-publication')
            if name.startswith('src/vault')
        ]
        # The real adapter exercises partial replies. It is outside VAULT_SOURCES
        # and must be linked exactly once alongside the fault-injected storage.
        adapter = 'src/vault_transfer.c'
        self.assertEqual(linked.count(adapter), 1)
        self.assertNotIn(adapter, injected)
        linked.remove(adapter)
        units = injected + linked
        self.assertEqual(len(units), len(set(units)))
        expected = [name for name in reference if name.startswith('src/vault')]
        self.assertCountEqual(expected, units)
        self.assertEqual(source_names('VAULT_SOURCES'), expected)
        self.assertNotIn('$(VAULT_SOURCES)', recipe_words('test-vault-publication'))
        for target in VAULT_FILE_TARGETS:
            if target == 'test-vault-publication':
                continue
            prerequisites = [
                name
                for line in make_lines()
                if re.match(rf"^{re.escape(target)}\s*:", line)
                for name in line.split('#', 1)[0].partition(':')[2].split()
            ]
            for words in (prerequisites, recipe_words(target)):
                self.assertEqual(words.count('$(VAULT_SOURCES)'), 1, target)
                actual = [name for name in vault_inputs(words) if name in units]
                self.assertEqual(actual, expected, target)

    def test_vault_index_owns_record_io_and_cache_progress(self):
        operations = SRC / 'vault.c'
        body = tokens(operations.read_text(encoding='utf-8'))
        if not (SRC / 'vault_files.c').exists():  # Historical quality baseline.
            self.assertIn('static int apply_record (', body)
            return
        index = SRC / 'vault_index.c'
        self.assertTrue(index.is_file())
        for target in VAULT_FILE_TARGETS:
            copies = 0 if target == 'test-vault-publication' else 1
            self.assertEqual(compile_recipe(target).count('src/vault_index.c'), copies, target)
        faults = ROOT / 'tests' / 'test_vault_publication.c'
        self.assertEqual(includes(faults).count('../src/vault_index.c'), 1)
        self.assertNotIn('vault_index.h', reachable(SRC / 'vault.h'))
        self.assertIn('vault_index.h', reachable(operations))
        denied = {'vault_access.h', 'vault_staging.h', 'vault_board_view.h', 'session.h'}
        self.assertTrue(denied.isdisjoint(reachable(index)))
        settings = tokens((SRC / 'vault_board_settings.c').read_text(encoding='utf-8'))
        for caller in (body, settings):
            for operation in ('begin', 'append_event'):
                self.assertIn('vault_index_' + operation + ' (', caller)
            self.assertNotRegex(caller, r'-> (?:broken|loaded|files_db|events_db)\b')
            self.assertNotRegex(caller, r'\b(?:db_at|journal_\w+|vault_record_\w+) \(')
        self.assertIn('vault_index_append_entry (', body)
        self.assertIn('vault_index_append_guide (', settings)

    def test_vault_readers_share_visibility_without_writing_records(self):
        operations = SRC / 'vault.c'
        if not (SRC / 'vault_files.c').exists():  # Historical quality baseline.
            self.assertIn(
                'VaultResult vault_list (', tokens(operations.read_text(encoding='utf-8'))
            )
            return
        source = SRC / 'vault_browse.c'
        for target in VAULT_FILE_TARGETS:
            copies = 0 if target == 'test-vault-publication' else 1
            self.assertEqual(compile_recipe(target).count('src/vault_browse.c'), copies, target)
        faults = ROOT / 'tests' / 'test_vault_publication.c'
        self.assertEqual(includes(faults).count('../src/vault_browse.c'), 1)
        for caller in (operations, source):
            self.assertIn('vault_lookup.h', reachable(caller))
        self.assertNotIn('vault_lookup.h', reachable(SRC / 'vault.h'))
        self.assertNotIn('vault_staging.h', reachable(source))
        body = tokens(source.read_text(encoding='utf-8'))
        self.assertIn('vault_access_existing (', body)
        self.assertIn('vault_filter_matches (', body)
        self.assertIn('vault_board_page (', body)
        self.assertIn('vault_payload_read (', body)
        self.assertNotRegex(body, r'\b(?:db_at|journal_\w+|vault_index_append_\w+) \(')

    def test_existing_file_edits_cannot_register_new_files(self):
        registration = SRC / 'vault.c'
        original = tokens(registration.read_text(encoding='utf-8'))
        if not (SRC / 'vault_files.c').exists():  # Historical quality baseline.
            self.assertIn('VaultResult vault_restore (', original)
            return
        source = SRC / 'vault_file_edit.c'
        body = tokens(source.read_text(encoding='utf-8'))
        for caller in (registration, source):
            self.assertIn('vault_destination.h', reachable(caller))
        self.assertNotIn('vault_destination.h', reachable(SRC / 'vault.h'))
        for op in (
            'hide',
            'restore',
            'category',
            'reclaim',
            'description',
            'rename',
            'owner',
            'ascii',
        ):
            self.assertIn('VaultResult vault_' + op + ' (', body)
            self.assertNotIn('VaultResult vault_' + op + ' (', original)
        for op in (
            'lock_destination',
            'access_pair',
            'access_property',
            'access_reclaim',
            'payload_restore',
            'index_append_event',
            'discard_file',
        ):
            self.assertIn('vault_' + op + ' (', body)
        self.assertNotRegex(
            body,
            r'\b(?:db_at|journal_\w+|vault_index_append_entry|vault_stage_\w+|vault_quota_next) \(',
        )

    def test_vault_board_settings_own_policy_and_grant_checks(self):
        files = SRC / 'vault.c'
        operations = tokens(files.read_text(encoding='utf-8'))
        if not (SRC / 'vault_files.c').exists():  # Historical quality baseline.
            self.assertIn('VaultResult vault_board_set (', operations)
            return
        source = SRC / 'vault_board_settings.c'
        for target in VAULT_FILE_TARGETS:
            copies = 0 if target == 'test-vault-publication' else 1
            self.assertEqual(
                compile_recipe(target).count('src/vault_board_settings.c'), copies, target
            )
        faults = ROOT / 'tests' / 'test_vault_publication.c'
        self.assertEqual(includes(faults).count('../src/vault_board_settings.c'), 1)
        self.assertNotIn('board_password.h', reachable(files))
        self.assertIn('board_password.h', reachable(source))
        self.assertIn('vault_access.h', reachable(source))
        self.assertTrue({'session.h', 'vault_staging.h'}.isdisjoint(reachable(source)))
        body = tokens(source.read_text(encoding='utf-8'))
        for op in ('board_set', 'board_metadata', 'password', 'unlock', 'log_policy'):
            self.assertIn('vault_' + op + ' (', body)
            self.assertNotIn('vault_' + op + ' (', operations)
        self.assertIn('vault_access_manage (', body)
        self.assertIn('board_password_check (', body)
        self.assertNotIn('vault_index_append_entry (', body)

    def test_vault_snapshot_owns_offline_projection(self):
        operations = tokens((SRC / 'vault.c').read_text(encoding='utf-8'))
        if not (SRC / 'vault_files.c').exists():  # Historical quality baseline.
            self.assertIn('vault_compact_index (', operations)
            return
        snapshot = SRC / 'vault_snapshot.c'
        for target in VAULT_FILE_TARGETS:
            copies = 0 if target == 'test-vault-publication' else 1
            self.assertEqual(compile_recipe(target).count('src/vault_snapshot.c'), copies, target)
        faults = ROOT / 'tests' / 'test_vault_publication.c'
        self.assertEqual(includes(faults).count('../src/vault_snapshot.c'), 1)
        denied = {'vault_access.h', 'vault_staging.h', 'vault_board_view.h', 'session.h'}
        self.assertTrue(denied.isdisjoint(reachable(snapshot)))
        body = tokens(snapshot.read_text(encoding='utf-8'))
        for name in ('vault_compact_index', 'vault_file_snapshot'):
            self.assertIn(name + ' (', body)
            self.assertNotIn(name + ' (', operations)
        for source in ('vault_browse.c', 'vault_board_settings.c', 'vault_snapshot.c'):
            content = tokens((SRC / source).read_text(encoding='utf-8'))
            self.assertIn('vault_index_next_id (', content)
        self.assertNotRegex(body, r'\b(?:db_at|journal_\w+|vault_record_\w+) \(')

    def test_vault_payload_streams_borrow_descriptors_without_index_access(self):
        source = SRC / 'vault_payload.c'
        journal = SRC / 'vault.c'
        if not (SRC / 'vault_files.c').exists():  # Historical quality baseline.
            self.assertIn('EVP_DigestUpdate (', tokens(journal.read_text(encoding='utf-8')))
            return
        self.assertNotIn('EVP_DigestUpdate (', tokens(journal.read_text(encoding='utf-8')))
        self.assertTrue(source.is_file())
        for target in VAULT_FILE_TARGETS:
            copies = 0 if target == 'test-vault-publication' else 1
            self.assertEqual(compile_recipe(target).count('src/vault_payload.c'), copies, target)
        faults = ROOT / 'tests' / 'test_vault_publication.c'
        self.assertEqual(includes(faults).count('../src/vault_payload.c'), 1)
        allowed = {'vault_payload.h', 'storage_sqlite.h', 'journal_io.h'}
        forbidden = (PRIVATE_HEADERS - allowed) | {'session_internal.h', 'session.h'}
        self.assertTrue(set(reachable(source)).isdisjoint(forbidden))
        self.assertIn('vault_payload.h', reachable(journal))
        body = tokens(source.read_text(encoding='utf-8'))
        self.assertNotRegex(
            body, r'\b(?:_?close|storage_close|storage_sync|_commit|fsync|vault_open) \('
        )

    def test_vault_reservations_use_locked_state_and_live_events(self):
        registration = SRC / 'vault.c'
        original = tokens(registration.read_text(encoding='utf-8'))
        if not (SRC / 'vault_files.c').exists():  # Historical quality baseline.
            self.assertIn('vault_upload_finish (', original)
            return
        source = SRC / 'vault_upload.c'
        for target in VAULT_FILE_TARGETS:
            copies = 0 if target == 'test-vault-publication' else 1
            self.assertEqual(compile_recipe(target).count('src/vault_upload.c'), copies, target)
        faults = ROOT / 'tests' / 'test_vault_publication.c'
        self.assertEqual(includes(faults).count('../src/vault_upload.c'), 1)
        for caller in (registration, source):
            self.assertIn('vault_live.h', reachable(caller))
            self.assertIn('vault_access.h', reachable(caller))
        for name in ('vault.h', 'vault_browse.c', 'vault_snapshot.c', 'vault_index.c'):
            self.assertNotIn('vault_live.h', reachable(SRC / name))
        body = tokens(source.read_text(encoding='utf-8'))
        for op in ('status', 'write', 'write_block', 'finish', 'cancel', 'protocol'):
            self.assertIn('VaultResult vault_upload_' + op + ' (', body)
            self.assertNotIn('VaultResult vault_upload_' + op + ' (', original)
        self.assertIn('VaultResult vault_upload_start_in (', original)
        self.assertIn('vault_access_existing (', body)
        self.assertIn('vault_index_append_event (', body)
        self.assertNotRegex(body, r'\b(?:db_at|journal_\w+|vault_index_append_entry) \(')

    def test_vault_staging_keeps_index_and_authorization_in_the_caller(self):
        source = SRC / 'vault_staging.c'
        journal = SRC / 'vault.c'
        if not (SRC / 'vault_files.c').exists():  # Historical quality baseline.
            self.assertIn('vault_upload_finish (', tokens(journal.read_text(encoding='utf-8')))
            return
        self.assertTrue(source.is_file())
        for target in VAULT_FILE_TARGETS:
            copies = 0 if target == 'test-vault-publication' else 1
            self.assertEqual(compile_recipe(target).count('src/vault_staging.c'), copies, target)
        faults = ROOT / 'tests' / 'test_vault_publication.c'
        self.assertEqual(includes(faults).count('../src/vault_staging.c'), 1)
        allowed = {
            'vault_staging.h',
            'vault_files.h',
            'vault_descriptor.h',
            'vault_payload.h',
            'storage_sqlite.h',
        }
        forbidden = (PRIVATE_HEADERS - allowed) | {'session_internal.h', 'session.h'}
        self.assertTrue(set(reachable(source)).isdisjoint(forbidden))
        for caller in (journal, SRC / 'vault_upload.c', SRC / 'vault_file_edit.c'):
            self.assertIn('vault_staging.h', reachable(caller))
            body = tokens(caller.read_text(encoding='utf-8'))
            for operation in (
                'vault_create_payload',
                'vault_link_upload',
                'vault_payload_resume',
                'vault_remove_payload',
            ):
                self.assertNotIn(operation + ' (', body)

    def test_vault_disk_usage_has_no_journal_or_session_state(self):
        source = SRC / 'vault_disk_usage.c'
        journal = SRC / 'vault.c'
        if not source.exists():
            self.assertIn('opendir (', tokens(journal.read_text(encoding='utf-8')))
            return
        for target in VAULT_FILE_TARGETS:
            self.assertEqual(compile_recipe(target).count('src/vault_disk_usage.c'), 1, target)
        allowed = {'vault_disk_usage.h', 'vault_files.h', 'vault_policy.h'}
        forbidden = (PRIVATE_HEADERS - allowed) | {'session_internal.h', 'session.h'}
        self.assertTrue(set(reachable(source)).isdisjoint(forbidden))
        self.assertIn('vault_disk_usage.h', reachable(journal))
        self.assertNotIn('opendir (', tokens(journal.read_text(encoding='utf-8')))

    def test_vault_access_only_reads_catalog_and_principal(self):
        source = SRC / 'vault_access.c'
        if not source.exists():  # The quality baseline checks grants inside the journal.
            vault = tokens((SRC / 'vault.c').read_text(encoding='utf-8'))
            self.assertIn('static int allowed (', vault)
            return
        targets = ('runtime', 'test-adapters', 'vaultctl', 'test-vault-core', 'test-upload-core')
        for target in targets:
            self.assertEqual(compile_recipe(target).count('src/vault_access.c'), 1, target)
        permitted = {'vault_access.h', 'vault_catalog.h', 'vault_policy.h', 'vault_record.h'}
        forbidden = (PRIVATE_HEADERS - permitted) | {'session_internal.h', 'db_index.h'}
        self.assertTrue(set(reachable(source)).isdisjoint(forbidden))
        self.assertIn('vault_access.h', reachable(SRC / 'vault.c'))

    def test_vault_board_views_use_catalog_grants_without_storage_or_sessions(self):
        source = SRC / 'vault_board_view.c'
        journal = SRC / 'vault.c'
        if not source.exists():  # The baseline constructs results under the journal lock.
            self.assertIn('VaultResult vault_boards (', tokens(journal.read_text(encoding='utf-8')))
            return
        for target in VAULT_FILE_TARGETS:
            self.assertEqual(compile_recipe(target).count('src/vault_board_view.c'), 1, target)
        allowed = {
            'vault_board_view.h',
            'vault_access.h',
            'vault_catalog.h',
            'vault_policy.h',
            'vault_record.h',
        }
        forbidden = (PRIVATE_HEADERS - allowed) | {'session_internal.h', 'session.h'}
        headers = set(reachable(source))
        self.assertTrue(headers.isdisjoint(forbidden))
        self.assertIn('vault_access.h', headers)
        self.assertIn('vault_board_view.h', reachable(SRC / 'vault_browse.c'))

    def test_vault_catalog_has_no_storage_or_session_dependency(self):
        source = SRC / 'vault_catalog.c'
        if not source.exists():  # The quality baseline keeps its index inside vault.c.
            self.assertIn('board_index (', tokens((SRC / 'vault.c').read_text(encoding='utf-8')))
            return
        for target in (
            'runtime',
            'test-adapters',
            'vaultctl',
            'test-vault-core',
            'test-upload-core',
        ):
            self.assertEqual(compile_recipe(target).count('src/vault_catalog.c'), 1, target)
        forbidden = PRIVATE_HEADERS - {'vault_catalog.h', 'vault_policy.h', 'vault_record.h'}
        self.assertTrue(
            set(reachable(source)).isdisjoint(forbidden | {'session_internal.h', 'db_index.h'})
        )
        self.assertIn('vault_catalog.h', reachable(SRC / 'vault.c'))

    def test_vault_policy_only_reads_values(self):
        source = SRC / 'vault_policy.c'
        if not source.exists():  # The baseline parses ACLs inside the journal.
            vault = tokens((SRC / 'vault.c').read_text(encoding='utf-8'))
            self.assertIn('static int acl_parse (', vault)
            return
        targets = ('runtime', 'test-adapters', 'vaultctl', 'test-vault-core', 'test-upload-core')
        for target in targets:
            self.assertEqual(compile_recipe(target).count('src/vault_policy.c'), 1, target)
        forbidden = PRIVATE_HEADERS - {'vault_policy.h'}
        self.assertTrue(set(reachable(source)).isdisjoint(forbidden | {'session_internal.h'}))
        self.assertIn('vault_policy.h', reachable(SRC / 'vault.c'))
        self.assertIn('utf8_scalar.h', reachable(source))

    def test_mail_pages_only_format_authorized_results(self):
        source = SRC / 'board_mail_pages.c'
        if not source.exists():  # The quality baseline predates the split.
            return
        recipe = compile_recipe('test-board-mail-pages')
        for name in ('src/board_mail_pages.c', 'src/messages.c'):
            self.assertEqual(recipe.count(name), 1)
        self.assertTrue(set(reachable(source)).isdisjoint({'mailbox.h', 'mail_repository.h'}))
        code = tokens(source.read_text(encoding='utf-8'))
        self.assertNotRegex(code, r'\b(?:mail_core_\w+|mailbox_\w+|mail_files_\w+) \(')

    def test_member_requests_delegate_article_and_profile_storage(self):
        source = SRC / 'board_member.c'
        if not source.exists():  # The quality baseline predates the split.
            return
        self.assertTrue(
            set(reachable(source)).isdisjoint(
                {'article_repository.h', 'board_store.h', 'profile_store.h', 'members.h'}
            )
        )
        code = tokens(source.read_text(encoding='utf-8'))
        self.assertNotRegex(
            code, r'\b(?:article_repository_\w+|catalog_read|article_mark_seen|profile_set) \('
        )
        self.assertIn('article_profile_author (', code)
        self.assertIn('member_core_profile_line_set (', code)

    def test_member_pages_only_format_authorized_results(self):
        source = SRC / 'board_member_pages.c'
        if not source.exists():  # The quality baseline predates the split.
            return
        recipe = compile_recipe('test-board-member-pages')
        for name in ('src/board_member_pages.c', 'src/board_request.c'):
            self.assertEqual(recipe.count(name), 1)
        self.assertTrue(
            set(reachable(source)).isdisjoint({'profile_store.h', 'members.h', 'moderation.h'})
        )
        code = tokens(source.read_text(encoding='utf-8'))
        self.assertNotRegex(
            code, r'\b(?:member_core_\w+|members_\w+|profile_visible|profile_value) \('
        )

    def test_group_publication_uses_the_committed_range(self):
        if not (SRC / 'group_epoch.c').exists():  # The baseline predates the split.
            return
        for name in ('board_member.c', 'board_management.c'):
            body = tokens((SRC / name).read_text(encoding='utf-8'))
            self.assertIn('board_vault_publish_group_move ( r , change )', body, name)
            self.assertNotRegex(body, r'\bGROUP_EPOCH_(?:ALL|NAMED)\b', name)
        for name in ('member_core.c', 'catalog_group_core.c'):
            body = tokens((SRC / name).read_text(encoding='utf-8'))
            self.assertIn('group_epoch_advance (', body, name)
        vault = tokens((SRC / 'board_vault.c').read_text(encoding='utf-8'))
        self.assertIn('group_epoch_next (', vault)
        self.assertNotIn('members_name (', vault)

    def check_topic_receipt(self, adapter, job, shared, body):
        self.assertNotIn('mmm_request ( s , BOARD_CONFERENCE )', body, adapter)
        if adapter == 'wani_bbs' or 'void mmm_topic_result (' not in shared:
            self.assertNotIn('mmm_topic_result (', body, adapter)
            jobs = re.findall(r'\bmmm_topic_request \( s , (\w+) ,', body)
            self.assertEqual(set(jobs), {job}, adapter)
            self.assertEqual(len(jobs), body.count('mmm_topic_request ('), adapter)
            self.assertIn(f'mmm_topic_request ( s , {job} , TOPIC_SEEN ,', body, adapter)
            if adapter != 'wani_bbs' and 'mmm_topic_command (' in shared:
                self.assertEqual(jobs, [job], adapter)
            return

        self.assertNotIn('mmm_topic_request (', body, adapter)
        self.assertEqual(body.count('mmm_topic_result ('), 1, adapter)
        self.assertIn(f'mmm_topic_result ( s , {job} , & u -> topic ,', body, adapter)
        route = shared.split('void mmm_topic_result (', 1)[1].split('static int submit (', 1)[0]
        self.assertNotIn('JOB_', route)
        self.assertEqual(route.count('mmm_topic_request ('), 1)
        self.assertIn('session_display_topic_rows (', route)
        receipt = (
            'if ( session_topic_can_mark ( s , reply ) ) { '
            'mmm_topic_request ( s , job , TOPIC_SEEN , reply -> position , NULL )'
        )
        self.assertIn(receipt, route)
        self.assertLess(route.index('session_display_topic_rows ('), route.index(receipt))

    def test_topic_requests_keep_their_ui_result_route(self):
        shared = tokens((SRC / 'session_mmm_conference.c').read_text(encoding='utf-8'))
        for adapter, job in (
            ('wani_bbs', 'JOB_WANI_TOPIC'),
            ('net_cock', 'JOB_NET_TOPIC'),
            ('vs', 'JOB_VS_TOPIC'),
        ):
            body = tokens((SRC / f'session_{adapter}.c').read_text(encoding='utf-8'))
            results = SRC / 'session_vs_results.c'
            if adapter == 'vs' and results.exists():
                self.assertEqual(list(session_units()).count(results), 1)
                self.assertTrue(set(reachable(results)).isdisjoint(PRIVATE_HEADERS))
                self.assertNotIn('void vs_result (', body)
                completion = tokens(results.read_text(encoding='utf-8'))
                self.assertIn('void vs_result (', completion)
                self.assertIn('case JOB_VS_TOPIC :', completion)
                self.assertNotIn('mmm_topic_request (', body)
                body += ' ' + completion
            self.assertRegex(body, rf'\b(?:case {job} :|job == {job}\b)', adapter)
            topic = SRC / 'session_wani_bbs_topic.c'
            if adapter == 'wani_bbs' and topic.exists():
                self.assertIn('wani_topic_result (', body, adapter)
                self.assertNotIn('mmm_topic_request (', body, adapter)
                body += ' ' + tokens(topic.read_text(encoding='utf-8'))
            if 'mmm_topic_request (' not in shared:  # Pre-extraction baseline.
                self.assertIn('mmm_request ( s , BOARD_CONFERENCE )', body, adapter)
                self.assertIn(f'mmm_submit ( s , q , {job} )', body, adapter)
                continue
            self.check_topic_receipt(adapter, job, shared, body)
            actions = ('TOPIC_POST', 'TOPIC_DELETE', 'TOPIC_UNREAD', 'TOPIC_HISTORY')
            if adapter == 'wani_bbs' or 'mmm_topic_command (' not in shared:
                self.assertNotIn('mmm_topic_command (', body, adapter)
                for action in actions:
                    self.assertIn(f'mmm_topic_request ( s , {job} , {action} ,', body, adapter)
                continue
            self.assertEqual(body.count('mmm_topic_command ('), 1, adapter)
            self.assertIn(f'mmm_topic_command ( s , {job} ,', body, adapter)
            route = shared.split('int mmm_topic_command (', 1)[1].split(
                'int mmm_topic_begin_page (', 1
            )[0]
            self.assertEqual(route.count('mmm_topic_request ('), len(actions) + 1)
            for action in (*actions, 'cursor -> action'):
                self.assertIn(f'mmm_topic_request ( s , job , {action} ,', route)
            request = shared.split('void mmm_topic_request (', 1)[1].split(
                'int mmm_topic_command (', 1
            )[0]
            self.assertIn('mmm_submit ( s , q , job )', request)

    def test_preference_mapping_is_shared(self):
        if not (SRC / 'preference_protocol.h').exists():  # The baseline predates the split.
            return
        for name in ('session_settings.c', 'session_mmm_services.c'):
            body = tokens((SRC / name).read_text(encoding='utf-8'))
            self.assertIn('preference_encode_fields (', body, name)
        worker = tokens((SRC / 'board_member.c').read_text(encoding='utf-8'))
        self.assertIn('preference_decode_fields (', worker)
        protocol = SRC / 'preference_protocol.h'
        self.assertTrue(
            set(reachable(protocol)).isdisjoint(
                {'members.h', 'member_settings_repository.h', 'session_internal.h', 'ui.h'}
            )
        )

    def test_login_display_policy_stays_in_member_core(self):
        source = SRC / 'board_authentication.c'
        if not source.exists():  # The baseline predates the split.
            return
        body = tokens(source.read_text(encoding='utf-8'))
        self.assertIn('member_core_login_display (', body)
        self.assertNotRegex(body, r'\bmember_core_(?:ui|language|theme|charset)_get \(')
        self.assertNotIn('member_settings_repository.h', reachable(source))

    def test_worker_display_names_are_owned(self):
        if not (SRC / 'member_display_name.c').exists():  # The baseline predates the split.
            return
        for name in ('authentication_core.c', 'board_chat.c', 'board_conference.c'):
            body = tokens((SRC / name).read_text(encoding='utf-8'))
            self.assertIn('member_display_name (', body, name)
            if name != 'authentication_core.c':  # Authentication still reads birthday.
                self.assertNotIn('profile_store.h', reachable(SRC / name), name)
                self.assertNotRegex(body, r'\b(?:members_name|profile_value) \(', name)
        self.assertIn('src/member_display_name.c', compile_recipe('test-authentication-core'))

    def test_worker_and_cores_share_member_revocation(self):
        if not (SRC / 'board_dispatch.c').exists():  # The baseline predates the split.
            return
        for name in (
            'board_dispatch.c',
            'board_wani.c',
            'activity_core.c',
            'article_core.c',
            'catalog_core.c',
            'identity_legacy.c',
            'link_core.c',
            'mail_core.c',
            'member_core.c',
        ):
            source = SRC / name
            self.assertIn('moderation.h', reachable(source), name)
            body = tokens(source.read_text(encoding='utf-8'))
            self.assertIn('moderation_session_revoked (', body, name)
            self.assertNotRegex(body, r'moderation_epoch \([^()]*\) (?:==|!=)', name)
            self.assertNotRegex(body, r'(?:==|!=) moderation_epoch \(', name)

    def test_storage_admission_is_shared(self):
        if not (SRC / 'storage_health.c').exists():  # The baseline predates the split.
            return
        for name in ('board_dispatch.c', 'authentication_core.c', 'board_link.c'):
            body = tokens((SRC / name).read_text(encoding='utf-8'))
            self.assertIn('storage_health (', body, name)
            self.assertNotRegex(
                body, r'\b(?:profile_store_broken|members_broken|extras_broken) \(', name
            )
        self.assertIn('src/storage_health.c', compile_recipe('test-authentication-core'))

    def test_article_dispatch_delegates_target_checks(self):
        source = SRC / 'board_article.c'
        if not source.exists():  # The quality baseline predates the split.
            return
        self.assertTrue(
            set(reachable(source)).isdisjoint(
                {'article_repository.h', 'board_store.h', 'board_policy.h', 'catalog.h'}
            )
        )
        code = tokens(source.read_text(encoding='utf-8'))
        self.assertNotRegex(code, r'\b(?:article_repository_\w+|catalog_read|policy_context) \(')
        for operation in ('article_check_selection', 'article_direct_board', 'article_read'):
            self.assertIn(operation + ' (', code)

    def test_article_pages_only_format_authorized_results(self):
        source = SRC / 'board_article_pages.c'
        if not source.exists():  # The quality baseline predates the split.
            return
        recipe = compile_recipe('test-board-article-pages')
        for name in ('src/board_article_pages.c', 'src/board_request.c'):
            self.assertEqual(recipe.count(name), 1)
        self.assertTrue(
            set(reachable(source)).isdisjoint({'article_repository.h', 'board_store.h'})
        )
        code = tokens(source.read_text(encoding='utf-8'))
        self.assertNotRegex(code, r'\b(?:article_repository_\w+|article_mark_seen|catalog_read) \(')

    def check_article_access_record(self):
        # Also run against the historical, unsplit quality baseline.
        split = (SRC / 'board_job.c').is_file()
        job = SRC / ('board_job.c' if split else 'board.c')
        worker = tokens(job.read_text(encoding='utf-8'))
        record = 'board_access_record' if split else 'access_record'
        self.assertRegex(
            worker,
            rf"\b{record} \( (\w+) -> feedback \. article_access , "
            r"\1 -> feedback \. article_access_id , \w+ -> user \)",
        )

    def check_worker_sources(self, sources):
        expected = {'src/board.c'}
        for module in (
            'board_request.c',
            'board_mail.c',
            'board_mail_pages.c',
            'board_article.c',
            'board_article_pages.c',
            'board_traversal.c',
            'board_feature_store.c',
            'board_vs.c',
            'board_wani.c',
            'board_net_cock.c',
            'board_subscriptions.c',
            'board_member.c',
            'board_member_pages.c',
            'board_authentication.c',
            'board_chat.c',
            'board_vault.c',
            'board_conference.c',
            'board_worker.c',
            'board_completion.c',
            'board_dispatch.c',
            'storage_health.c',
            'member_display_name.c',
            'group_epoch.c',
            'board_record.c',
            'board_thread.c',
            'board_journal.c',
            'board_index.c',
            'board_store.c',
            'board_job.c',
            'board_access.c',
            'board_moves.c',
            'board_management.c',
            'link_adapter.c',
            'board_link.c',
            'board_deletions.c',
            'catalog_group_store.c',
            'application_store.c',
            'member_settings_store.c',
            'mmm_notes_store.c',
        ):
            if (SRC / module).is_file():
                expected.add('src/' + module)
        if sources or len(expected) > 1:
            self.assertTrue(expected.issubset(sources))
            self.assertEqual(len(sources), len(set(sources)))
            for target in ('runtime', 'test-adapters'):
                self.assertIn('$(BOARD_WORKER_SOURCES)', compile_recipe(target))

    def test_worker_audit_does_not_infer_events_from_display(self):
        # The quality baseline predates the split. Policy journal records also
        # have a text field, but are storage inputs, not worker completions.
        sources = [
            name
            for line in make_lines()
            if (match := re.match(r"^BOARD_WORKER_SOURCES\s*=\s*(.+)$", line.split("#", 1)[0]))
            for name in match[1].split()
        ]
        self.check_worker_sources(sources)
        for path in sorted({ROOT / name for name in sources} | {SRC / 'board.c'}):
            worker = tokens(path.read_text(encoding='utf-8'))
            self.assertNotRegex(worker, r"\b(?:strn?cmp|strstr|sscanf) \( \w+ -> text\b", path.name)
        self.check_article_access_record()


if __name__ == '__main__':
    unittest.main()
