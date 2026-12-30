"""Choose a Web form route using the capabilities of the current locked connection."""

from dataclasses import dataclass
import re

from .bbs_transport import MAX_RECORD_ID, BridgeError
from .commands import CORE_UPDATES, RUNTIME_UPDATES, SESSION_UPDATES, action_arguments, core_update


# Typed result lists share the action form and return the Core's opaque next position.
DISCOVERY = {
    'board.news': ('board_news', '{date}', 'NEWSFROM {cursor} {date}'),
    'mail.news': ('mail_news', '{date}', 'MAIL NEWSFROM {cursor} {date}'),
    'mail.inbox': ('mail_inbox', '', 'MAIL +'),
    'mail.sent': ('mail_sent', '', 'MAIL +'),
    'mail.unread': ('mail_unread', '', 'MAIL +'),
    'file.boards': ('file_boards', '', 'FILEBOARDS {cursor}'),
    'file.list': ('files', '', 'FILES {cursor}'),
    'file.subtree': ('files', '{path}', 'FILESINFROM {cursor} {path}'),
    'file.search': ('file_search', '{query}', 'FILESEARCHFROM {cursor} {query}'),
    'file.search_in': (
        'file_search',
        '{path}|{query}',
        'FILESEARCHFROM {cursor} {path}|{query}',
    ),
    'file.news': ('file_news', '{path}|{date}', 'FILENEWSFROM {cursor} {path}|{date}'),
    'profile.list': ('profiles', '*', 'PROFILESFROM {cursor} *'),
    'profile.search': ('profiles', '{query}', 'PROFILESFROM {cursor} {query}'),
    'profile.find': ('profile_find', '{field} {query}', 'PROFILESFROM {cursor} {query}'),
    'profile.group': ('profile_group', '', 'PROFILESFROM {cursor} *'),
}
EXTRA_VIEWS = {
    'board.unread': ('article_unread', '', 'UNREAD 0 {cursor}', 'board'),
    'profile.self': ('profile_login', '', 'PROFILE', ''),
    'profile.view': ('profile_login', '{login}', 'PROFILE {login}', ''),
    'settings.prefs': ('preferences', '', 'PREFS', ''),
    'admin.application': ('application', '', 'APPLICATION {user}', 'user'),
    'admin.connections': ('connections', '', 'CONNECTIONS', ''),
    'board.new': ('article_new', '', 'NEW', 'board'),
    'board.prev': ('article_prev', '', 'PREV', 'article'),
    'board.next': ('article_next', '', 'NEXT', 'article'),
    'board.parent': ('article_parent', '', 'PARENT', 'article'),
    'board.child': ('article_child', '', 'CHILD', 'article'),
    'board.scan': (
        'article_scan',
        '{order} {scope} {author} {query}',
        'SCAN {order} {scope} {author} {query}',
        'board',
    ),
    'mail.scan': ('mail_scan', '{order}', 'MAIL SCAN {order}', ''),
    'mail.prev': ('mail_previous', '', 'MAIL P', 'mail_current'),
    'mail.next': ('mail_next', '', 'MAIL N', ''),
    'mail.repeat': ('mail_read', '', 'MAIL L', 'mail_current'),
    'mail.attachments': ('mail_files', '', 'MAIL FILES {cursor}', ''),
    'file.children': ('file_children', '{path}', 'FILECHILDREN {path}', ''),
    'file.detail': ('file_detail', '', 'FILE {id}', 'id'),
    'file.text': ('file_text', '', 'FILETYPE {id} {cursor}', 'id'),
    'file.audit': ('file_audit', '', 'FILEAUDIT {cursor}', ''),
    'file.history': ('file_history', '', 'FILEHISTORY 0 {cursor}', ''),
    'file.stats': ('file_stats', '', 'FILESTATS 0 {cursor}', ''),
    'admin.audit': ('article_audit', '', 'AUDIT {cursor}', ''),
    'admin.audit_article': ('article_audit', '', 'AUDIT {cursor} ARTICLE {id}', 'id'),
    'admin.audit_actor': ('article_audit', '{login}', 'AUDIT {cursor} ACTOR {login}', ''),
    'admin.members': ('member_list', '', 'MEMBERS {cursor}', ''),
    'admin.applications': ('applications', '', 'APPLICATIONS {cursor}', ''),
}
SEARCH_ACTIONS = ('board.search', 'board.author', 'mail.search')
CHECK_START = {
    'board.check': 'ARTICLES {scope}',
    'mail.check': 'MAIL',
    'file.check': 'FILES {path}',
}
CHECK_CONTROL = {
    'check.next': 'check_next',
    'check.done': 'check_done',
    'check.cancel': 'check_cancel',
}
SESSION_VIEWS = {
    'chat.online': 'chat_online',
    'chat.room': 'chat_room',
    'chat.preferences': 'chat_prefs',
    'chat.status': 'chat_status',
    'online': 'chat_online',
    'file.batch_list': 'batch_list',
    'board.resume': 'article_draft',
    'mail.resume': 'mail_draft',
}
UPLOAD_VIEWS = {'file.upload_status': 'upload_status', 'mail.upload_status': 'mail_upload'}
CONNECTION_HISTORY = {
    'userlog': 'userlog',
    'userstats': 'userstats',
    'admin.userlog': 'userlog',
    'admin.userstats': 'userstats',
}


def valid_position(value):
    """A JSON cursor must be an integer, including zero but excluding booleans."""
    return type(value) is int and 0 <= value <= MAX_RECORD_ID


def search_positions(payload, state):
    cursor = payload.get('cursor', 0)
    board = payload.get('search_board', state.get('board', 0))
    for position in (cursor, board):
        if not valid_position(position):
            raise ValueError('Invalid search position')
    return cursor, board


def dialogue_active(state):
    """Return whether a BBS dialogue owns the next line. Check route-specific modes separately."""
    return any(state.get(key) for key in ('editing', 'secret', 'chat', 'gather'))


async def select_board(bridge, board):
    """Under the caller's lock, return a blocking reply instead of continuing past it."""
    if not board:
        return None
    selected = await bridge.exchange('BOARD ' + str(int(board)))
    if 'ERR ' in selected['text'] or bridge.state.get('secret'):
        return selected
    return None


def target_id(value, message):
    if not re.fullmatch(r'[0-9]{1,10}', value) or not 1 <= int(value) <= MAX_RECORD_ID:
        raise ValueError(message)
    return int(value)


@dataclass(frozen=True)
class ViewRequest:
    kind: str
    ident: int = 0
    cursor: int = 0
    path: str | None = None

    async def fetch(self, bridge):
        if self.path is None:
            return await bridge.view(self.kind, self.ident, self.cursor)
        return await bridge.view(self.kind, self.ident, self.cursor, self.path)


def validate_link_action(body):
    """Accept only the management socket's action and peer fields."""
    if set(body) - {'action', 'peer'} or body.get('action') not in (
        'status',
        'pause',
        'resume',
        'retry',
    ):
        raise ValueError('Unknown link action')
    if body['action'] != 'status' and not re.fullmatch('[0-9a-f]{64}', str(body.get('peer', ''))):
        raise ValueError('Invalid peer identity')


def parse_query(payload) -> tuple[ViewRequest, str]:
    """Check a direct view request before board selection can alter the session."""
    kind = payload['kind']
    # Explicit operations; all of these still pass the core's ACL checks.
    number = int(payload.get('id', 1))
    cursor = int(payload.get('cursor', 0 if kind in ('mail', 'tree') else 1))
    if not 0 <= number <= MAX_RECORD_ID or not 0 <= cursor <= MAX_RECORD_ID:
        raise ValueError('Invalid number')
    commands = {
        'boards': f'BOARDS {max(cursor, 1)}',
        'notes': f'NOTES {max(cursor, 1)}',
        'read': f'READ {number}',
        'mail': 'MAIL +' if cursor else 'MAIL LIST',
        'mail_read': f'MAIL READ {number}',
        'files': f'FILES {max(cursor, 1)}',
        'profile': f'PROFILEID {number}',
        'tree': f'TREE {number}' + (f' {cursor}' if cursor else ''),
        'readglobal': f'READGLOBAL {number}',
    }
    if kind not in commands:
        raise ValueError('Invalid view')
    path = ''
    if kind == 'files' and payload.get('path'):
        path = payload['path']
        if (
            not isinstance(path, str)
            or len(path.encode()) > 48
            or any(ord(c) < 32 for c in path)
            or '|' in path
        ):
            raise ValueError('Invalid file board')
        commands[kind] = f'FILESINFROM {max(cursor, 1)} {path}'
    return ViewRequest(kind, number, cursor, path), commands[kind]


@dataclass(frozen=True)
class UpdateRequest:
    key: str
    confirmed: bool
    fields: dict


@dataclass(frozen=True)
class FormAction:
    key: str
    item: dict
    args: dict
    payload: dict

    @classmethod
    def parse(cls, key, payload, state, vault_sigop):
        """Use the registered form and its confirmation rules before selecting a protocol."""
        args, item = action_arguments(
            key,
            payload.get('values', {}),
            {**state, 'vault_sigop': vault_sigop},
            payload.get('confirmed') is True,
        )
        if state.get('chat') and item['group'] != 'chat':
            raise BridgeError('Leave the chat before this operation')
        if state.get('secret'):
            raise BridgeError('Finish or cancel the current password prompt first')
        return cls(key, item, args, payload)

    def _update(self, names):
        return UpdateRequest(
            self.key, self.item['confirm'], core_update(self.key, self.args, names)
        )

    def _session_view(self, state) -> ViewRequest | None:
        """Use the session view's own cursor, scope or upload identifier."""
        key = self.key
        if key in SESSION_VIEWS:
            return ViewRequest(SESSION_VIEWS[key])
        if key in CONNECTION_HISTORY:
            cursor, _ = search_positions(self.payload, state)
            scope = 'ALL' if key.startswith('admin.') else ''
            return ViewRequest(CONNECTION_HISTORY[key], cursor=cursor, path=scope)
        if key in UPLOAD_VIEWS:
            ident = target_id(self.args['id'], 'Invalid upload ID')
            return ViewRequest(UPLOAD_VIEWS[key], ident)
        return None

    def control(self, state) -> ViewRequest | UpdateRequest | None:
        """Resolve controls before leaving mail. Only unmatched forms proceed to navigation."""
        key = self.key
        if state.get('core_runtime_controls') == 1:
            if key == 'usertable':
                cursor, _ = search_positions(self.payload, state)
                return ViewRequest('usertable', cursor=cursor)
            if key in RUNTIME_UPDATES:
                return self._update(RUNTIME_UPDATES[key])
        if state.get('core_session_controls') == 1:
            view = self._session_view(state)
            if view is not None:
                return view
            if key in SESSION_UPDATES:
                return self._update(SESSION_UPDATES[key])
        if state.get('core_updates') == 1 and key in CORE_UPDATES:
            if key != 'profile.handle' or state.get('user'):
                return self._update(CORE_UPDATES[key])
        return None

    def navigation(self, state) -> ViewRequest | str:
        """Resolve a typed view or the legacy command for the same form and cursor."""
        command = self.item['command'].format(**self.args).rstrip()
        if state.get('core_operations') == 1:
            if self.key in CHECK_START:
                _, board = search_positions(self.payload, state)
                scope = CHECK_START[self.key].format(**self.args)
                return ViewRequest('check_start', board, 0, scope)
            if self.key in CHECK_CONTROL:
                return ViewRequest(CHECK_CONTROL[self.key])
        if self.key in EXTRA_VIEWS:
            return self._extra_view(state, command)
        if self.key in DISCOVERY:
            return self._discover(state, command)
        if self.key in SEARCH_ACTIONS:
            return self._search(state, command)
        return command

    def _extra_view(self, state, command):
        cursor, board = search_positions(self.payload, state)
        kind, path, continuation, source = EXTRA_VIEWS[self.key]
        if state.get('core_operations') != 1:
            return continuation.format(cursor=cursor, **self.args) if cursor else command
        if source in ('id', 'user'):
            ident = target_id(self.args[source], 'Invalid target ID')
        else:
            ident = board if source == 'board' else state.get(source, 0)
        return ViewRequest(kind, ident, cursor, path.format(**self.args))

    def _discover(self, state, command):
        cursor, board = search_positions(self.payload, state)
        kind, parameters, continuation = DISCOVERY[self.key]
        args = self.args
        if state.get('core_discovery') != 1:
            return continuation.format(cursor=cursor, **args) if cursor else command
        ident = board if kind == 'board_news' else 0
        if kind == 'profile_group':
            group_id = args['group']
            if not re.fullmatch(r'[0-9]{1,3}', group_id) or not 1 <= int(group_id) <= 100:
                raise ValueError('Invalid member group')
            ident = int(group_id)
        if kind == 'profile_find':
            args = {**args, 'field': args['field'].upper()}
        return ViewRequest(kind, ident, cursor, parameters.format(**args).rstrip())

    def _search(self, state, command):
        cursor, board = search_positions(self.payload, state)
        if self.key == 'mail.search':
            query = self.args['query'].strip()
            kind, board, parameters = 'mail_search', 0, query
            if cursor:
                command = f'MAIL SEARCHFROM {cursor} {query}'
        else:
            scope = self.args['scope'].upper()
            author = self.args.get('author', '*').strip()
            query = self.args.get('query', '*').strip()
            if (
                scope not in ('HERE', 'SUBTREE', 'ALL')
                or not 0 < len(author.encode()) <= 32
                or any(c.isspace() for c in author)
            ):
                raise ValueError('Invalid article search filter')
            kind, parameters = 'find', f'{scope} {author} {query}'
            command = f'FINDFROM {cursor} {parameters}' if cursor else f'FIND {parameters}'
        if not 0 < len(query.encode()) <= 80:
            raise ValueError('Search text must be 1 to 80 bytes')
        if state.get('core_search') == 1:
            return ViewRequest(kind, board, cursor, parameters)
        return command
