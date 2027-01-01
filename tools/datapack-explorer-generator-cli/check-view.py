#!/usr/bin/env python3
"""check-view.py <output dir> <web site dir> [--url=/official-server/datapack-explorer/] [--shots=<dir> <page>...]

Open every generated page in a headless Firefox as a phone and as a desktop, and
fail when the view is broken:
- the page is wider than the screen
- a text or an image is drawn over another one
- a file the page shows is missing (image, style sheet, background)
The web site dir holds what the pages take from the site: css/ and images/.
--shots writes the picture of some pages instead, to look at them.
The script measuring the pages runs in this tool: the pages themselves have none."""
import base64
import functools
import http.server
import json
import os
import posixpath
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

SCREENS = (("phone", 360, 740), ("desktop", 1280, 900))
FRAMES = 8
BATCH = 64
START_TIMEOUT = 60
BATCH_TIMEOUT = 300
SHOWN_PROBLEMS = 60

MEASURE = r"""
const [pages, width, height, frameCount, done] = arguments;
const SLACK = 3;

function describe(node) {
    const element = node.nodeType === Node.TEXT_NODE ? node.parentElement : node;
    const text = node.nodeType === Node.TEXT_NODE ? node.data : (node.getAttribute("src") || "");
    const style = element.getAttribute("class") || element.id;
    return "<" + element.localName + (style ? " " + style : "") + "> " + text.trim().slice(0, 40);
}

function shownBoxes(page) {
    const boxes = [];
    const walker = page.createTreeWalker(page.body, NodeFilter.SHOW_ELEMENT | NodeFilter.SHOW_TEXT);
    const range = page.createRange();
    while (walker.nextNode()) {
        const node = walker.currentNode;
        let rects = [];
        if (node.nodeType === Node.TEXT_NODE) {
            if (node.data.trim() !== "") {
                range.selectNodeContents(node);
                rects = range.getClientRects();
            }
        } else if (node.localName === "img")
            rects = node.getClientRects();
        for (const rect of rects)
            if (rect.width > SLACK && rect.height > SLACK)
                boxes.push({node, left: rect.left, right: rect.right, top: rect.top, bottom: rect.bottom});
    }
    return boxes;
}

function firstOverlap(boxes) {
    boxes.sort((a, b) => a.top - b.top);
    let active = [];
    for (const box of boxes) {
        active = active.filter(other => other.bottom > box.top + SLACK);
        for (const other of active)
            if (other.node !== box.node && other.left + SLACK < box.right && box.left + SLACK < other.right)
                return describe(other.node) + " | " + describe(box.node);
        active.push(box);
    }
    return null;
}

function measure(page) {
    const problems = [];
    const root = page.documentElement;
    const boxes = shownBoxes(page);
    if (Math.max(root.scrollWidth, page.body.scrollWidth) > width) {
        let widest = null;
        for (const element of page.body.querySelectorAll("*")) {
            const right = element.getBoundingClientRect().right;
            if (right > width && (widest === null || right >= widest.right))
                widest = {right, element};
        }
        problems.push("wider than the screen: " + root.scrollWidth + "px, "
                      + (widest ? describe(widest.element) : "body"));
    }
    const overlap = firstOverlap(boxes);
    if (overlap !== null)
        problems.push("drawn over each other: " + overlap);
    if (!page.querySelector('meta[name="viewport"][content*="width=device-width"]'))
        problems.push("no viewport for the phones");
    return problems;
}

const results = {};
let next = 0;
let running = 0;
document.body.textContent = "";
function work(frame) {
    if (next === pages.length) {
        frame.remove();
        if (--running === 0)
            done(results);
        return;
    }
    const url = pages[next++];
    frame.onload = () => {
        try {
            results[url] = measure(frame.contentDocument);
        } catch (error) {
            results[url] = ["not measured: " + error];
        }
        work(frame);
    };
    frame.src = url;
}
while (running < frameCount) {
    const frame = document.createElement("iframe");
    frame.style.cssText = "border:0;scrollbar-width:none;width:" + width + "px;height:" + height + "px";
    document.body.append(frame);
    running++;
}
for (const frame of [...document.querySelectorAll("iframe")])
    work(frame);
"""


class SiteHandler(http.server.SimpleHTTPRequestHandler):
    """The generated pages at their url, the rest from the web site."""
    protocol_version = "HTTP/1.1"

    def __init__(self, *args, output, website, url, missing, **kwargs):
        self.output, self.website, self.url, self.missing = output, website, url, missing
        super().__init__(*args, directory=website, **kwargs)

    def translate_path(self, path):
        path = posixpath.normpath(urllib.parse.unquote(path.split("?", 1)[0].split("#", 1)[0]))
        root = self.website
        if (path + "/").startswith(self.url):
            root, path = self.output, path[len(self.url):]
        return os.path.join(root, path.lstrip("/"))

    def do_GET(self):
        if self.path == "/empty":
            body = b"<!DOCTYPE html><title>check</title><body></body>"
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        else:
            if self.path != "/favicon.ico" and not os.path.isfile(self.translate_path(self.path)):
                self.missing.setdefault(self.path, urllib.parse.urlsplit(self.headers.get("Referer", "")).path)
            super().do_GET()

    def end_headers(self):
        self.send_header("Cache-Control", "max-age=3600")
        super().end_headers()

    def log_message(self, *args):
        pass


class Firefox:
    """Marionette, the remote control built in Firefox: json over a local socket."""

    def __init__(self):
        binary = shutil.which("firefox") or shutil.which("firefox-esr")
        if binary is None:
            raise RuntimeError("firefox is not installed")
        self.home = tempfile.mkdtemp(prefix="check-view-")
        with open(os.path.join(self.home, "user.js"), "w", encoding="utf-8") as f:
            f.write('user_pref("marionette.port", 0);\nuser_pref("network.proxy.type", 0);\n'
                    'user_pref("network.http.referer.defaultPolicy", 2);\n')
        self.process = subprocess.Popen(
            [binary, "--headless", "--no-remote", "--marionette", "--profile", self.home],
            env=dict(os.environ, HOME=self.home), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.buffer = b""
        self.socket = None
        self.count = 0
        try:
            self.connect()
        except BaseException:
            self.close()
            raise

    def connect(self):
        port_file = os.path.join(self.home, "MarionetteActivePort")
        limit = time.monotonic() + START_TIMEOUT
        port = ""
        while not port:
            if time.monotonic() > limit or self.process.poll() is not None:
                raise RuntimeError("firefox does not start")
            time.sleep(0.1)
            if os.path.isfile(port_file):
                with open(port_file, encoding="ascii") as f:
                    port = f.read().strip()
        self.socket = socket.create_connection(("127.0.0.1", int(port)), timeout=BATCH_TIMEOUT + 30)
        self.receive()
        self.call("WebDriver:NewSession", {})
        self.call("WebDriver:SetTimeouts", {"script": BATCH_TIMEOUT * 1000})

    def receive(self):
        while b":" not in self.buffer:
            self.read()
        size, self.buffer = self.buffer.split(b":", 1)
        while len(self.buffer) < int(size):
            self.read()
        message, self.buffer = self.buffer[:int(size)], self.buffer[int(size):]
        return json.loads(message)

    def read(self):
        data = self.socket.recv(1 << 20)
        if not data:
            raise RuntimeError("firefox stopped")
        self.buffer += data

    def call(self, command, parameters):
        self.count += 1
        message = json.dumps([0, self.count, command, parameters]).encode()
        self.socket.sendall(str(len(message)).encode() + b":" + message)
        _, _, error, result = self.receive()
        if error:
            raise RuntimeError(f"{command}: {error['message']}")
        return result

    def close(self):
        if self.socket:
            self.socket.close()
        self.process.terminate()
        try:
            self.process.wait(20)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
        shutil.rmtree(self.home, ignore_errors=True)


def is_redirect(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return 'http-equiv="refresh"' in f.read(400)


def generated_pages(output):
    """every page but the ones only sending to another, which is checked itself"""
    pages = []
    for folder, _, files in os.walk(output):
        paths = [os.path.join(folder, name) for name in files if name.endswith(".html")]
        pages += [os.path.relpath(path, output) for path in paths if not is_redirect(path)]
    return sorted(pages)


def page_url(url, page):
    return urllib.parse.quote(url + page)


def check(firefox, origin, url, pages):
    problems = []
    for screen, width, height in SCREENS:
        for start in range(0, len(pages), BATCH):
            urls = [page_url(url, page) for page in pages[start:start + BATCH]]
            firefox.call("WebDriver:Navigate", {"url": origin + "/empty"})
            found = firefox.call("WebDriver:ExecuteAsyncScript", {
                "script": MEASURE, "args": [urls, width, height, FRAMES]})["value"]
            for address in urls:
                problems += [f"{screen} {address}: {problem}" for problem in found[address]]
    return problems


def write_shots(firefox, origin, url, pages, target):
    os.makedirs(target, exist_ok=True)
    firefox.call("WebDriver:SetWindowRect", {"width": 1400, "height": 4200})
    for screen, width, _ in SCREENS:
        for page in pages:
            firefox.call("WebDriver:Navigate", {"url": origin + "/empty"})
            firefox.call("WebDriver:ExecuteAsyncScript", {
                "script": """const [url, width, done] = arguments;
                    const frame = document.createElement("iframe");
                    document.body.style.margin = 0;
                    frame.style.cssText = "border:0;display:block;width:" + width + "px;height:740px";
                    frame.onload = () => {
                        frame.style.height = Math.min(4000, frame.contentDocument.documentElement.scrollHeight) + "px";
                        requestAnimationFrame(() => requestAnimationFrame(() => done(null)));
                    };
                    frame.src = url;
                    document.body.append(frame);""",
                "args": [page_url(url, page), width]})
            frame = firefox.call("WebDriver:FindElement", {"using": "css selector", "value": "iframe"})["value"]
            shot = firefox.call("WebDriver:TakeScreenshot", {"id": list(frame.values())[0], "full": False})["value"]
            name = os.path.join(target, page.replace("/", "_")[:-len(".html")] + f"-{screen}.png")
            with open(name, "wb") as f:
                f.write(base64.b64decode(shot))
            print(name)


def main():
    options = [a for a in sys.argv[1:] if a.startswith("--")]
    names = [a for a in sys.argv[1:] if not a.startswith("--")]
    url, shots = "/official-server/datapack-explorer/", None
    for option in options:
        if option.startswith("--url="):
            url = option[len("--url="):]
        elif option.startswith("--shots="):
            shots = option[len("--shots="):]
        else:
            sys.exit(__doc__)
    if len(names) < 2 or (len(names) > 2) != (shots is not None):
        sys.exit(__doc__)
    output, website = names[0], names[1]
    pages = generated_pages(output)
    if not pages or not os.path.isdir(os.path.join(website, "css")):
        sys.exit(f"ERROR no page in {output} or no css/ in {website}")
    missing = {}
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(
        SiteHandler, output=output, website=website, url=url, missing=missing))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    origin = f"http://127.0.0.1:{server.server_address[1]}"
    firefox = Firefox()
    try:
        if shots is not None:
            write_shots(firefox, origin, url, names[2:], shots)
            return
        problems = check(firefox, origin, url, pages)
    finally:
        firefox.close()
        server.shutdown()
    problems += [f"missing {path}, asked by {page}" for path, page in sorted(missing.items())]
    for problem in problems[:SHOWN_PROBLEMS]:
        print("ERROR " + problem)
    if len(problems) > SHOWN_PROBLEMS:
        print(f"... {len(problems) - SHOWN_PROBLEMS} more")
    print(f"{len(pages)} pages on {len(SCREENS)} screens, {len(problems)} problems")
    sys.exit(1 if problems else 0)


if __name__ == "__main__":
    main()
