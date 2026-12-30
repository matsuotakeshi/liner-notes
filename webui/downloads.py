"""Serve one-use download links and direct POST downloads through the BBS."""

from urllib.parse import quote

from aiohttp import web

from .bbs_transport import MAX_RECORD_ID
from .http_boundary import object_body
from .transfers import abort_download, open_download, stream_download


class DownloadRoutes:
    """Treat a ticket as a request reference. The live session still opens the file."""

    def __init__(self, current, base):
        self.current = current
        self.base = base

    async def ticket(self, request):
        session = self.current(request, mutate=True)
        body = await object_body(request)
        ident = int(body['id'])
        if not 1 <= ident <= MAX_RECORD_ID:
            raise ValueError('Invalid file ID')
        name = body.get('name', f'file-{ident}.bin')
        if (
            not isinstance(name, str)
            or not name
            or len(name.encode()) > 100
            or any(c in name for c in '/\\\r\n\0')
        ):
            raise ValueError('Invalid filename')
        token = session.issue_download(ident, name, body.get('kind'))
        return web.json_response({'url': self.base + 'api/download/' + token})

    async def download(self, request):
        session = self.current(request, mutate=request.method == 'POST')
        if request.method == 'GET':
            body = session.take_download(request.match_info['ticket'])
            if body is None:
                raise web.HTTPNotFound()
        else:
            body = await object_body(request)
        ident = int(body['id'])
        private = body.get('kind') == 'mail'
        if not session.bridge.state.get('user') or not 1 <= ident <= MAX_RECORD_ID:
            raise web.HTTPForbidden()
        async with session.bridge.lock:
            source = await open_download(session.bridge, ident, private=private)
            response_stream = self._response(request, body, ident, source)
            await response_stream.prepare(request)
            try:
                await stream_download(session.bridge, source, response_stream.write)
                await response_stream.write_eof()
            except BaseException:
                await abort_download(session.bridge, source)
                if request.transport:
                    request.transport.close()
                raise
            return response_stream

    @staticmethod
    def _response(request, body, ident, source):
        response_stream = web.StreamResponse(
            headers={
                'Content-Type': 'application/octet-stream',
                'Content-Disposition': f'attachment; filename="file-{ident}.bin"',
                'X-File-Size': str(source.size),
                'Content-Length': str(source.size),
                'Cache-Control': 'no-store',
                'X-Content-Type-Options': 'nosniff',
                'X-Content-SHA256': source.digest,
            }
        )
        if request.method == 'GET':
            response_stream.headers['Content-Disposition'] = (
                "attachment; filename*=UTF-8''" + quote(body['name'], safe='')
            )
        return response_stream
