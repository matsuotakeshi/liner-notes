"""Choose a Web form route using the capabilities of the current locked connection."""

from dataclasses import dataclass
import re

from .bbs_transport import BridgeError
from .commands import CORE_UPDATES, RUNTIME_UPDATES, SESSION_UPDATES, action_arguments, core_update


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

def search_positions(payload, state):
    cursor = payload.get('cursor', 0)
    board = payload.get('search_board', state.get('board', 0))
    for position in (cursor, board):
        if type(position) is not int or not 0 <= position <= 2147483646:
            raise ValueError('Invalid search position')
    return cursor, board

def target_id(value, message):
    if not re.fullmatch(r'[0-9]{1,10}', value) or not 1 <= int(value) <= 2147483646:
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

    def _update(self):
        return UpdateRequest(self.key, self.item['confirm'], core_update(self.key, self.args))

    def control(self, state) -> ViewRequest | UpdateRequest | None:
        """Resolve controls before leaving mail. Only unmatched forms proceed to navigation."""
        key = self.key
        if state.get('core_runtime_controls') == 1:
            if key == 'usertable':
                cursor, _ = search_positions(self.payload, state)
                return ViewRequest('usertable', cursor=cursor)
            if key in RUNTIME_UPDATES:
                return self._update()
        if state.get('core_session_controls') == 1:
            if key in SESSION_VIEWS:
                return ViewRequest(SESSION_VIEWS[key])
            if key in CONNECTION_HISTORY:
                cursor, _ = search_positions(self.payload, state)
                scope = 'ALL' if key.startswith('admin.') else ''
                return ViewRequest(CONNECTION_HISTORY[key], cursor=cursor, path=scope)
            if key in UPLOAD_VIEWS:
                ident = target_id(self.args['id'], 'Invalid upload ID')
                return ViewRequest(UPLOAD_VIEWS[key], ident)
            if key in SESSION_UPDATES:
                return self._update()
        if state.get('core_updates') == 1 and key in CORE_UPDATES:
            if key != 'profile.handle' or state.get('user'):
                return self._update()
        return None
