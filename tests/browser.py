"""End-to-end check using a local stock package, with no firmware fixtures in Git."""
import argparse
from functools import partial
import hashlib
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import io
from pathlib import Path
from threading import Thread
from urllib.parse import urlsplit
import zipfile

from playwright.sync_api import sync_playwright, expect

MAIN = 'FT-710_MAIN_V0112.SFL'
DISPLAY = 'FT-710_DISPLAY_V0108.SFL'
RELEASE = {
    MAIN: '4e45001f07f624ec84fb241b84e3d0d10c826aeb8be888d2a7a82832462f410e',
    DISPLAY: '29db30f7284273248bc3130bd9db301eecd11018754712e779092fb75c54bb0e',
}


def selection(name, content):
    return {'name': name, 'mimeType': 'application/octet-stream', 'buffer': content}


def check_archive(data):
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        assert sorted(archive.namelist()) == sorted('FT-710/' + n for n in RELEASE)
        assert archive.testzip() is None
        for name, digest in RELEASE.items():
            assert hashlib.sha256(archive.read('FT-710/' + name)).hexdigest() == digest


def run(origin, bundle, channel):
    with zipfile.ZipFile(bundle) as archive:
        stock = {n: archive.read(next(p for p in archive.namelist() if p.endswith(n))) for n in RELEASE}
    main, display = (selection(n, stock[n]) for n in (MAIN, DISPLAY))
    with sync_playwright() as pw:
        browser = pw.chromium.launch(channel=channel, headless=True)
        page = browser.new_page(accept_downloads=True, viewport={'width': 1366, 'height': 950})
        calls, errors = [], []
        page.on('request', lambda r: calls.append((r.method, r.url, r.post_data is not None)))
        page.on('pageerror', lambda e: errors.append(str(e)))
        page.goto(origin, wait_until='networkidle')
        screen = page.locator('main .intro img')
        expect(screen).to_be_visible()
        assert screen.evaluate('img => img.naturalWidth === 800 && img.naturalHeight === 480')
        picker, save, status = (page.locator(i) for i in ('#picker', '#save', '#status'))
        clear = page.locator('#reset')
        def disabled():
            expect(save).to_have_attribute('aria-disabled', 'true')
            assert save.get_attribute('href') is None
        def ready():
            expect(status).to_have_class('success', timeout=15000)
            expect(save).to_have_attribute('aria-disabled', 'false')
        def reject(file_list):
            picker.set_input_files(file_list)
            expect(status).to_have_class('error')
            disabled()
        def download():
            ready()
            with page.expect_download() as event:
                save.click()
            item = event.value
            assert item.suggested_filename == 'FT-710-KD9WI-v1.0-SD.zip'
            content = Path(item.path()).read_bytes()
            check_archive(content)
            return content

        disabled()
        picker.set_input_files(str(bundle))
        first = download()
        print('Stock ZIP produces both exact release files, CRCs valid.')
        bad = bytearray(stock[MAIN])
        bad[len(bad)//2] ^= 1
        reject([selection(MAIN, bytes(bad)), display])
        reject([display, display])
        reject([selection('broken.zip', b'PK')])
        reject([selection(MAIN, stock[MAIN][:-1])])
        with zipfile.ZipFile(io.BytesIO(first)) as z:
            reject([selection(MAIN, z.read('FT-710/' + MAIN)), display])
        print('Corruption, duplicates, malformed ZIP, truncation and previously modified inputs blocked.')
        picker.set_input_files([display])
        expect(page.locator('#DISPLAY span')).to_have_text('Verified')
        disabled()
        picker.set_input_files([main])
        assert first == download()
        clear.click()
        disabled()
        picker.set_input_files([main, display])
        assert first == download()
        print('One file at a time, reversed order and multi-select passed.')
        clear.click()
        pattern = '**/patches/*.delta'
        for action in ('corrupt', 'abort'):
            def cancel_or_corrupt(route):
                if action == 'abort':
                    route.abort()
                else:
                    route.fulfill(status=200,body=b'corrupt')
            page.route(pattern, cancel_or_corrupt)
            reject([display, main])
            page.unroute(pattern)
        print('Damaged and interrupted patch downloads left no usable link.')
        page.set_viewport_size({'width': 360, 'height': 800})
        picker.set_input_files(str(bundle))
        ready()
        assert page.evaluate('document.documentElement.scrollWidth <= window.innerWidth')
        page.locator('summary').click()
        expect(page.locator('.steps')).to_be_visible()
        assert not errors, errors
        for method, url, has_body in calls:
            parsed = urlsplit(url)
            assert method == 'GET' and not has_body and url.startswith(origin)
            assert not parsed.query and not parsed.fragment
            assert parsed.path.endswith(('/', '.css', '.js', '.delta', '.svg', '.ico', '/ft-710-screen.png')), url
        print('Mobile layout passed. Browser requests used only static GET paths.')
        print('ZIP SHA-256', hashlib.sha256(first).hexdigest())
        browser.close()


class Quiet(SimpleHTTPRequestHandler):
    def log_message(self, *args):
        pass


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('Python assertions must be enabled.')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bundle',type=Path)
    parser.add_argument('--url')
    parser.add_argument('--browser',default='chrome')
    args = parser.parse_args()
    if args.url:
        run(args.url.rstrip('/')+'/', args.bundle, args.browser)
    else:
        docs = Path(__file__).resolve().parents[1] / 'docs'
        with ThreadingHTTPServer(('127.0.0.1',0),partial(Quiet,directory=str(docs))) as server:
            Thread(target=server.serve_forever,daemon=True).start()
            try:
                run(f'http://127.0.0.1:{server.server_port}/', args.bundle,args.browser)
            finally:
                server.shutdown()
