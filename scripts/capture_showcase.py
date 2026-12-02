"""Check the staged Pages site and refresh its desktop screenshot (requires Playwright).

Install the Python playwright package and its Chromium browser, then run this file.
Pass --executable to use an existing compatible Chromium installation.
"""
import argparse
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from tempfile import TemporaryDirectory
from threading import Thread

from playwright.sync_api import sync_playwright

from build_showcase import ROOT, build


def verify(page, base_url, width, height):
    page.set_viewport_size({"width": width, "height": height})
    page.goto(base_url)
    page.evaluate("document.fonts.ready")
    assert page.get_by_role("heading", name="Luthier", exact=True).is_visible()
    assert page.evaluate("document.documentElement.scrollWidth <= window.innerWidth")
    assert page.evaluate("document.fonts.check('16px \"Luthier Display\"')")
    for view in ["Workshop", "Rhythm", "Easy mode"]:
        selector = page.get_by_role("link", name=view, exact=True)
        selector.focus()
        selector.press("Enter")
        page.locator("#editor-image").evaluate("img => img.decode()")
        assert selector.get_attribute("aria-current") == "true"
        assert page.locator("#editor-image").evaluate("img => img.naturalWidth > 0")
        assert page.locator("#full-image").get_attribute("href") == selector.evaluate("link => link.href")
    page.get_by_role("link", name="Get Beta 3").click()
    assert page.url.endswith("#downloads")
    assert page.get_by_role("table").get_by_role("link").count() == 6


def capture(executable, output):
    with TemporaryDirectory() as temp:
        build(Path(temp) / "luthier")
        handler = partial(SimpleHTTPRequestHandler, directory=temp)
        with ThreadingHTTPServer(("127.0.0.1", 0), handler) as server:
            Thread(target=server.serve_forever, daemon=True).start()
            try:
                with sync_playwright() as playwright:
                    url = f"http://127.0.0.1:{server.server_port}/luthier/"
                    sizes = [(320, 760), (390, 844), (768, 1024), (1600, 1240)]
                    for width, height in sizes:
                        browser = playwright.chromium.launch(executable_path=executable)
                        page = browser.new_page(device_scale_factor=1)
                        errors = []
                        page.on("pageerror", lambda error: errors.append(str(error)))
                        page.on("requestfailed", lambda request: errors.append(request.url))
                        page.on("response", lambda response: errors.append(response.url)
                                if response.status >= 400 else None)
                        verify(page, url, width, height)
                        if (width, height) == sizes[-1]:
                            page.evaluate("window.scrollTo(0, 0)")
                            page.locator(".button").evaluate("link => link.blur()")
                            output.parent.mkdir(parents=True, exist_ok=True)
                            page.screenshot(path=output)
                        assert not errors, errors
                        browser.close()
            finally:
                server.shutdown()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable")
    parser.add_argument("--output", type=Path, default=ROOT / "docs/assets/showcase-desktop.png")
    args = parser.parse_args()
    capture(args.executable, args.output)
