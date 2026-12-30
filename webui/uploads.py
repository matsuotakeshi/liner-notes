"""Web upload admission, synchronous and background submission, and progress queries."""

from aiohttp import web

from .transfers import UploadMetadata


class UploadRoutes:
    """Resolve the requesting session before accessing managed upload state."""

    def __init__(self, current, uploads):
        self.current = current
        self.uploads = uploads

    async def progress(self, request):
        session = self.current(request)
        return web.json_response({'transfers': self.uploads.progress(session)})

    async def upload(self, request):
        session = self.current(request, mutate=True)
        if not session.bridge.state.get('user'):
            raise web.HTTPForbidden()
        self.uploads.check_admission(session)
        asynchronous = request.headers.get('X-Upload-Async') == '1'
        private = request.query.get('kind') == 'mail'
        metadata = UploadMetadata.from_headers(request.headers)
        staged = await self.uploads.receive(request, session, metadata, private)

        def disconnected():
            return request.transport is None or request.transport.is_closing()

        if not asynchronous:
            return await self.uploads.register(staged, disconnected)

        self.uploads.start(staged)
        return web.json_response({'transfer': staged.token, 'accepted': True}, status=202)

    async def transfer_status(self, request):
        session = self.current(request)
        return web.json_response(self.uploads.status(session, request.match_info['token']))

    async def resume_list(self, request):
        session = self.current(request)
        return web.json_response({'uploads': self.uploads.resume_list(session)})
