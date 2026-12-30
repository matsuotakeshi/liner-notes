"""Execute Web form actions and view queries under the current BBS session lock."""

import re

from .bbs_transport import BridgeError
from .http_boundary import object_body
from .operations import FormAction, UpdateRequest, ViewRequest, parse_query


class FormRoutes:
    """Coordinate typed requests, legacy navigation and upload cancellation receipts."""

    def __init__(self, browser, resumes, log):
        self.browser = browser
        self.resumes = resumes
        self.log = log

    async def _apply_update(self, bridge, update):
        result = await bridge.update(update.key, flag=update.confirmed, **update.fields)
        # Cleanup follows the BBS acknowledgement. A local failure cannot undo cancellation.
        if update.key in ('file.upload_cancel', 'mail.upload_cancel') and result['mutation']['ok']:
            try:
                kind = 'mail' if update.key.startswith('mail.') else 'public'
                self.resumes.remove(bridge.state, kind, update.fields['id'])
            except OSError:
                self.log.warning('Upload cancelled but its Web resume record could not be removed')
        return result

    async def operate(self, request):
        session = self.browser.current(request, mutate=True)
        payload = await object_body(request)
        key = payload['action']
        async with session.bridge.lock:
            state = session.bridge.state
            form = FormAction.parse(key, payload, state, session.vault_sigop)
            control = form.control(state)
            if isinstance(control, UpdateRequest):
                return self.browser.response(
                    session, await self._apply_update(session.bridge, control)
                )
            if control is None:
                if state.get('mail') and form.item['group'] != 'mail':
                    await session.bridge.exchange('MAIL EXIT')
                # MAIL EXIT may replace the state, including capabilities and current IDs.
                control = form.navigation(session.bridge.state)
            if isinstance(control, ViewRequest):
                return self.browser.response(session, await control.fetch(session.bridge))
            result = await session.bridge.exchange(control)
            if form.item['edit'] and session.bridge.state.get('editing'):
                preview = await session.bridge.exchange('/PREVIEW')
                result['preview'] = preview['text']
        return self.browser.response(session, result)

    @staticmethod
    async def _file_role(session, path):
        # Display hint only. The core still authorizes every management command.
        # Read fixed protocol headers, not the freely editable board guide.
        session.vault_sigop = False
        if not session.bridge.state.get('user'):
            return
        path = '' if path == '-' else path
        while True:
            info = await session.bridge.exchange('FILEBOARDINFO ' + (path or '-'))
            pattern = (
                r'^FILEBOARDSETTING [^\r\n]+\r\nDISPLAY [^\r\n]*\r\nSIGOP legacy-member:'
                + str(session.bridge.state['user'])
                + r'\r\n'
            )
            if re.match(pattern, info['text']):
                session.vault_sigop = True
                return
            if not path:
                return
            path = path.rsplit('/', 1)[0] if '/' in path else ''

    async def query(self, request):
        session = self.browser.current(request, mutate=True)
        payload = await object_body(request)
        view, command = parse_query(payload)
        async with session.bridge.lock:
            if (
                session.bridge.state.get('editing')
                or session.bridge.state.get('secret')
                or session.bridge.state.get('chat')
                or session.bridge.state.get('gather')
            ):
                raise BridgeError('Finish or cancel the current dialogue before changing views')
            if payload.get('board'):
                selected = await session.bridge.exchange('BOARD ' + str(int(payload['board'])))
                if 'ERR ' in selected['text'] or session.bridge.state.get('secret'):
                    return self.browser.response(session, selected)
            if session.bridge.state.get('mail') and view.kind not in ('mail', 'mail_read'):
                await session.bridge.exchange('MAIL EXIT')
            if session.bridge.state.get('core_views') == 1:
                result = await view.fetch(session.bridge)
            else:
                result = await session.bridge.exchange(command)
            if view.kind == 'files':
                await self._file_role(session, payload.get('path', '-'))
        return self.browser.response(session, result)
