"""HTTP origin, response policy and the public files served by the Web UI."""

import asyncio
import hashlib
from pathlib import Path
import re
from urllib.parse import urlsplit

from aiohttp import web

from .bbs_transport import BridgeError

ROOT = Path(__file__).resolve().parent


class TemplateError(Exception):
    pass


async def object_body(request):
    value = await request.json()
    if not isinstance(value, dict):
        raise ValueError('Expected a JSON object')
    return value


def require_websocket_csrf(request, csrf):
    protocols = {
        part.strip() for part in request.headers.get('Sec-WebSocket-Protocol', '').split(',')
    }
    if 'csrf.' + csrf not in protocols:
        raise web.HTTPForbidden()


def browser_socket(*, max_msg_size):
    # Only negotiate the application protocol, never the CSRF proof.
    return web.WebSocketResponse(
        protocols=('liner-notes-v1',), heartbeat=30, max_msg_size=max_msg_size
    )


class HttpBoundary:
    """Validate one site's settings before accepting any browser requests."""

    def __init__(self, cfg, log):
        self.log = log
        origin = cfg['origin'].rstrip('/')
        parsed = urlsplit(origin)
        if (
            parsed.scheme not in ('http', 'https')
            or not parsed.netloc
            or parsed.path
            or parsed.query
            or parsed.fragment
        ):
            raise ValueError('origin must be an exact http(s) origin')
        base = cfg.get('base_path', '/notes/')
        if not re.fullmatch(r'/(?:[A-Za-z0-9_-]+/)*', base):
            raise ValueError('Invalid base_path')
        secure = cfg.get('secure_cookies', True)
        if not secure and cfg.get('listen', '127.0.0.1') not in ('127.0.0.1', '::1'):
            raise ValueError('Insecure development mode must bind loopback')
        self.origin = origin
        self.host = parsed.netloc
        self.base = base
        self.secure = secure
        self.cookie = 'liner_notes_web_' + hashlib.sha256(base.encode()).hexdigest()[:12]

    @web.middleware
    async def check(self, request, handler):
        if request.host != self.host:
            raise web.HTTPForbidden(text='Unexpected Host')
        if request.method not in ('GET', 'HEAD') or request.path.endswith(('/events', '/terminal')):
            if request.headers.get('Origin') != self.origin:
                raise web.HTTPForbidden(text='Origin rejected')
        try:
            response = await handler(request)
        except BridgeError as error:
            response = web.json_response({'error': str(error)}, status=409)
        except TemplateError:
            self.log.exception('Web template could not be loaded')
            response = web.json_response(
                {'error': 'Web template unavailable; check template files and permissions'},
                status=500,
            )
        except (ValueError, KeyError, TypeError, UnicodeError) as error:
            response = web.json_response(
                {'error': 'Invalid request: ' + str(error)[:160]}, status=400
            )
        except (ConnectionError, asyncio.TimeoutError):
            response = web.json_response({'error': 'BBS connection unavailable'}, status=503)
        except OSError:
            self.log.exception('Web file operation failed')
            response = web.json_response(
                {'error': 'Web file access failed; check service logs and permissions'}, status=500
            )
        self._protect(response)
        return response

    @staticmethod
    def _protect(response):
        response.headers['X-Content-Type-Options'] = 'nosniff'
        response.headers['Referrer-Policy'] = 'same-origin'
        response.headers['Content-Security-Policy'] = (
            "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'self'"
        )
        response.headers['Cache-Control'] = 'no-store'


class SiteFiles:
    """Serve known assets and look up the station's templates on each request."""

    def __init__(self, cfg):
        self.cfg = cfg

    async def index(self, request):
        directory = Path(self.cfg.get('templates', str(ROOT / 'templates')))

        def template(name):
            path = directory / name
            try:
                try:
                    return path.read_text(encoding='utf-8')
                except FileNotFoundError:
                    return (ROOT / 'templates' / name).read_text(encoding='utf-8')
            except (OSError, UnicodeError) as error:
                raise TemplateError(name) from error

        return web.Response(
            text=template('index.html').replace('{{components}}', template('components.html')),
            content_type='text/html',
        )

    @staticmethod
    async def asset(request):
        name = request.match_info['name']
        if name not in (
            'app.js',
            'reports-ui.js',
            'style.css',
            'xterm.js',
            'xterm-fit.js',
            'xterm.css',
            'terminal-ui.js',
        ):
            raise web.HTTPNotFound()
        return web.FileResponse(ROOT / 'static' / name)
