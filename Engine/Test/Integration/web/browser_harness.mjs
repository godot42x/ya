#!/usr/bin/env node
// Browser harness for the wasm product: serve, drive a headless Chrome over CDP, capture
// the engine's own log from inside the page, screenshot the moment it stops, and report.
//
// Why this shape, and why no package manager:
//   * The wasm build's only host-side needs are (a) an HTTP origin and (b) a browser that
//     can run it. Node ships an HTTP server and, since v22, a global WebSocket; Chrome
//     ships the DevTools protocol. So this file has ZERO npm dependencies: no puppeteer,
//     no playwright, nothing to install, nothing to keep in sync with Chrome's version.
//     (A playwright browser cache exists on this machine, but pulling it in would make the
//     harness depend on a global npm tree the repository does not own.)
//   * The log channel is the protocol's own Runtime.consoleAPICalled, not a patched
//     console.* in the page: a page-side hook competes with the Emscripten shell for
//     window.onerror, and an injected binding silently no-ops when it is not installed.
//     Reading what the renderer actually printed has no install step to get wrong.
//   * The stop condition is a MARKER the engine prints, not a sleep. A fixed sleep either
//     truncates a slow wasm instantiation or wastes the timeout; neither is reproducible.
//
// Usage:
//   node Engine/Test/Integration/web/browser_harness.mjs [options]
//
//   --dir <path>          directory to serve           (default build/wasm/wasm32/release)
//   --entry <file>        entry document, with optional query such as index.html?frames=120
//                          (default ya-runtime.html)
//   --marker <text>       completion marker (substring; repeatable; ALL must appear)
//                          default: "SDLNativeWindow::init()" and "Failed to create window"
//                          -- the window step plus where it currently dies. The marker names
//                          the FRONTIER, so exit 0 means "the engine still stops here"; when
//                          a renderer/backend moves the frontier, this default is the thing
//                          to update (a silent pass would be worse).
//   --timeout <seconds>   overall budget               (default 90)
//   --out <dir>           artefact directory           (default build/web-harness/latest)
//   --chrome <path>       browser binary               (default: the system Chrome)
//   --window-size <WxH>   viewport                     (default 1280x720)
//   --marker-only         do not stop on a page error (keep collecting until marker/timeout)
//   --expect-centre R,G,B assert the engine canvas holds this colour at its CENTRE and at THREE CORNERS
//                          (top-left, top-right, bottom-left). A centre-only check passes for a single
//                          pixel or for a clear; the corners are what say a draw covered the drawable.
//                          Right for a frame that is ONE colour (a clear, a fill).
//   --expect-point X,Y,R,G,B  the same assertion at a named canvas pixel (repeatable). A frame that draws
//                          regions -- a panel over a textured background -- states two facts about two
//                          places, which centre+corners cannot express without them being one colour.
//
// Artefacts written to --out:
//   console.log     every page console line + CDP log/exception entry, with elapsed ms
//   summary.json    exit status, stop reason, markers, timings, HTTP requests, page facts
//   screenshot.png  the page at the instant the run stopped
//
// Exit code convention (stable, for CI):
//   0  marker observed (the engine reached the point the marker names)
//   1  harness/internal failure (browser launch, CDP, filesystem) -- environment, not engine
//   2  timeout: marker never appeared
//   3  startup or page exception, including teardown after the marker
//   64 bad usage

import { createServer } from 'node:http';
import { spawn } from 'node:child_process';
import { createReadStream, statSync } from 'node:fs';
import fs from 'node:fs/promises';
import path from 'node:path';
import os from 'node:os';
import { fileURLToPath } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const REPO = path.resolve(HERE, '..', '..', '..', '..');

const EXIT = { ok: 0, harness: 1, timeout: 2, pageError: 3, pixelMismatch: 4, usage: 64 };

// How long one evidence call may take before the run gives up on it and reports what it has. The stop reason and
// the console log are never optional; the screenshot and the page facts are, because a renderer that is busy
// running a wasm frame can leave a CDP request pending indefinitely.
const EVIDENCE_TIMEOUT_MS = 15000;

// What the page prints when the engine's main() returns. Written by the web template's Module.onExit.
// The engine prints this when its run stops. It is OUR line, emitted by AppKernel::reportFrameStats, not an emscripten
// event: onExit depends on how emscripten unwinds main (exception vs force_exit vs cancel), and a stop condition must
// not rest on something we do not control.
const ENGINE_EXIT_MARKER = '[ya] engine stopped after';

async function withTimeout(promise, ms, fallback, what) {
    let timer = null;
    const timeout = new Promise((resolve) => {
        timer = setTimeout(() => {
            console.log('harness: ' + what + ' did not return within ' + ms + 'ms; continuing without it');
            resolve(fallback);
        }, ms);
    });
    try {
        return await Promise.race([promise, timeout]);
    } finally {
        if (timer !== null) clearTimeout(timer);
    }
}

const DEFAULT_MARKERS = ['SDLNativeWindow::init()', 'Failed to create window'];

// The engine prints ANSI colours even into a browser console; artefacts should be greppable.
const ANSI_ESCAPE = /\x1b\[[0-9;]*[A-Za-z]/g;

function parseArgs(argv) {
    const options = {
        dir: path.join(REPO, 'build', 'wasm', 'wasm32', 'release'),
        entry: 'ya-runtime.html',
        markers: [],
        timeoutSec: 90,
        out: path.join(REPO, 'build', 'web-harness', 'latest'),
        chrome: undefined,
        windowSize: '1280x720',
        stopOnPageError: true,
        // --frames N: load with ?frames=N and stop when the ENGINE says it exited. The engine still runs its loop
        // synchronously inside main(), so that line is the moment the JS thread becomes free again -- waiting for it
        // is what makes a screenshot deterministic instead of a race against a busy renderer.
        frames: 0,
        expectPoints: [],
    };
    for (let index = 0; index < argv.length; index += 1) {
        const argument = argv[index];
        const next = () => {
            const value = argv[index + 1];
            if (value === undefined) throw new Error(argument + ' needs a value');
            index += 1;
            return value;
        };
        switch (argument) {
            case '--dir': options.dir = path.resolve(next()); break;
            case '--entry': options.entry = next(); break;
            case '--marker': options.markers.push(next()); break;
            case '--timeout': options.timeoutSec = Number(next()); break;
            case '--out': options.out = path.resolve(next()); break;
            case '--chrome': options.chrome = next(); break;
            case '--window-size': options.windowSize = next(); break;
            case '--marker-only': options.stopOnPageError = false; break;
            case '--frames': options.frames = Number(next()); break;
            case '--expect-centre': {
                // "R,G,B" (0-255): the run only passes if the centre of the engine's own canvas holds this
                // value in the screenshot. A screenshot is evidence only if something asserts on it;
                // "the picture looks right" is not a criterion a CI run can apply.
                const parts = next().split(',').map(Number);
                if (parts.length !== 3 || parts.some(Number.isNaN)) {
                    throw new Error('--expect-centre wants R,G,B (0-255)');
                }
                options.expectCentre = parts;
                break;
            }
            case '--expect-point': {
                // "X,Y,R,G,B" in ENGINE-CANVAS pixels, repeatable. The canvas is offset inside the page, so
                // naming a window pixel instead would silently test the shell's chrome.
                const parts = next().split(',').map(Number);
                if (parts.length !== 5 || parts.some(Number.isNaN)) {
                    throw new Error('--expect-point wants X,Y,R,G,B (canvas pixels, 0-255)');
                }
                options.expectPoints.push({ x: parts[0], y: parts[1], rgb: [parts[2], parts[3], parts[4]] });
                break;
            }
            case '--help': case '-h':
                console.log('browser_harness: options are documented in the header of this file');
                process.exit(EXIT.ok);
                break;
            default: throw new Error('unknown option: ' + argument);
        }
    }
    if (options.frames > 0) {
        // The engine's own exit line is the stop condition; it proves the JS thread is free, which is what the
        // evidence steps below need.
        options.markers = [ENGINE_EXIT_MARKER];
    }
    if (options.markers.length === 0) options.markers = DEFAULT_MARKERS.slice();
    if (!Number.isFinite(options.timeoutSec) || options.timeoutSec <= 0) throw new Error('--timeout must be a positive number');
    return options;
}

const MIME = {
    '.html': 'text/html; charset=utf-8',
    '.js': 'text/javascript; charset=utf-8',
    '.mjs': 'text/javascript; charset=utf-8',
    '.wasm': 'application/wasm',
    '.data': 'application/octet-stream',
    '.json': 'application/json',
    '.png': 'image/png',
    '.ico': 'image/x-icon',
    '.css': 'text/css; charset=utf-8',
};

// A static server for exactly one directory. Port 0 lets the OS pick a free one, so this
// can never collide with (and never disturbs) anything already listening -- notably the
// editor control server on 127.0.0.1:59379.
function startServer(rootDir, entry) {
    const requests = [];
    const server = createServer((request, response) => {
        const started = Date.now();
        let relative = decodeURIComponent(new URL(request.url, 'http://placeholder').pathname);
        if (relative === '/' || relative === '') relative = '/' + entry;
        // Browsers ask for a favicon before the page's own script runs; a 404 for it would be the
        // first "error" in every log and would hide the first real one.
        if (relative === '/favicon.ico') {
            response.writeHead(204).end();
            return;
        }
        const resolved = path.resolve(rootDir, '.' + relative);
        const finish = (status, bytes, file) => requests.push({ url: request.url, status, bytes, file, ms: Date.now() - started });
        if (!resolved.startsWith(rootDir + path.sep)) {
            response.writeHead(403).end('forbidden');
            finish(403, 0);
            return;
        }
        fs.stat(resolved).then((stats) => {
            if (!stats.isFile()) {
                response.writeHead(404).end('not found');
                finish(404, 0);
                return;
            }
            response.writeHead(200, {
                'content-type': MIME[path.extname(resolved).toLowerCase()] || 'application/octet-stream',
                'content-length': String(stats.size),
                'cache-control': 'no-store',
            });
            let sent = 0;
            const stream = createReadStream(resolved);
            stream.on('data', (chunk) => { sent += chunk.length; });
            stream.on('error', () => response.destroy());
            stream.on('end', () => finish(200, sent, path.relative(rootDir, resolved)));
            stream.pipe(response);
        }).catch(() => {
            response.writeHead(404).end('not found');
            finish(404, 0);
        });
    });
    return new Promise((resolve, reject) => {
        server.once('error', reject);
        server.listen(0, '127.0.0.1', () => resolve({ server, port: server.address().port, requests }));
    });
}

function findChrome(explicit) {
    if (explicit) return explicit;
    const candidates = [
        '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
        '/Applications/Chromium.app/Contents/MacOS/Chromium',
        '/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge',
        '/usr/bin/google-chrome',
        '/usr/bin/chromium',
        '/usr/bin/chromium-browser',
    ];
    return candidates.find((candidate) => {
        try {
            return statSync(candidate).isFile();
        } catch (error) {
            return false;
        }
    });
}

// --remote-debugging-port=0 makes Chrome write the chosen port (and the browser websocket
// path) itself, so the harness never has to guess a port and never races a listener.
async function waitForDevToolsPort(userDataDir, deadlineMs) {
    const file = path.join(userDataDir, 'DevToolsActivePort');
    while (Date.now() < deadlineMs) {
        try {
            const text = await fs.readFile(file, 'utf8');
            const [port, wsPath] = text.split('\n');
            if (port && wsPath) return { port: Number(port), wsPath: wsPath.trim() };
        } catch (error) { /* not written yet */ }
        await new Promise((resolve) => setTimeout(resolve, 50));
    }
    throw new Error('Chrome did not write DevToolsActivePort in time');
}

class Cdp {
    constructor(ws) {
        this.ws = ws;
        this.nextId = 1;
        this.pending = new Map();
        this.listeners = [];
        ws.addEventListener('message', (event) => {
            const message = JSON.parse(event.data);
            if (message.id !== undefined) {
                const entry = this.pending.get(message.id);
                if (!entry) return;
                this.pending.delete(message.id);
                if (message.error) entry.reject(new Error(message.error.message + ' (' + message.error.code + ')'));
                else entry.resolve(message.result);
                return;
            }
            for (const listener of this.listeners) listener(message);
        });
    }

    static async connect(url, timeoutMs) {
        const ws = new WebSocket(url);
        await new Promise((resolve, reject) => {
            const timer = setTimeout(() => reject(new Error('CDP websocket open timed out')), timeoutMs);
            ws.addEventListener('open', () => { clearTimeout(timer); resolve(); }, { once: true });
            ws.addEventListener('error', () => { clearTimeout(timer); reject(new Error('CDP websocket failed to open')); }, { once: true });
        });
        return new Cdp(ws);
    }

    send(method, params, sessionId) {
        const id = this.nextId++;
        const message = { id, method, params: params || {} };
        if (sessionId) message.sessionId = sessionId;
        return new Promise((resolve, reject) => {
            this.pending.set(id, { resolve, reject });
            this.ws.send(JSON.stringify(message));
        });
    }

    onEvent(listener) { this.listeners.push(listener); }

    close() { try { this.ws.close(); } catch (error) { /* already closed */ } }
}

function describeConsoleArg(argument) {
    if (!argument) return '';
    switch (argument.type) {
        case 'string': return String(argument.value);
        case 'number': case 'boolean': return String(argument.value);
        case 'undefined': return 'undefined';
        case 'object': return argument.preview ? formatPreview(argument.preview) : (argument.description || '[object]');
        default: return argument.description === undefined ? String(argument.value) : argument.description;
    }
}

function formatPreview(preview) {
    if (!preview.properties) return preview.description || '[object]';
    return '{' + preview.properties.map((property) => property.name + ': ' + (property.value === undefined ? property.type : property.value)).join(', ') + '}';
}

// Read the pixel at the centre of the ENGINE's canvas out of the screenshot, and compare it with the
// colour the run was asked to produce.
//
// No image library: CDP writes a non-interlaced 8-bit PNG, and Node ships zlib, so the four PNG
// filters are the whole decoder. Zero dependencies is the same reason the rest of this file has none
// (see the header): nothing to install, nothing to keep in sync with Chrome's version.
// Where the canvas is sampled. The centre alone is not an assertion that a DRAW reached the drawable: one
// pixel, or a clear, satisfies it. The corners are what separate "the program rasterised the whole canvas"
// from "something wrote one pixel", so all four are checked against the same expected colour and any
// disagreement fails the run.
//
// The inset keeps the sample off the exact border, where a canvas edge or a browser scrollbar can be caught.
const PIXEL_PROBE_POINTS = [
    { name: 'centre', at: (w, h) => ({ x: Math.round(w / 2), y: Math.round(h / 2) }) },
    { name: 'top-left', at: () => ({ x: 2, y: 2 }) },
    { name: 'top-right', at: (w) => ({ x: w - 3, y: 2 }) },
    { name: 'bottom-left', at: (w, h) => ({ x: 2, y: h - 3 }) },
];

async function sampleCanvasPoints(pngPath, pageFacts, expected) {
    const canvas = pageFacts && pageFacts.canvases && pageFacts.canvases[0];
    if (!canvas || !canvas.rect || canvas.rect.width <= 0 || canvas.rect.height <= 0) {
        return { ok: false, reason: 'the page reported no sized canvas to sample', expected, centre: null, sampled: null, points: [] };
    }

    const image = await decodePng(await fs.readFile(pngPath));
    const width = Math.round(canvas.rect.width);
    const height = Math.round(canvas.rect.height);
    const points = [];
    for (const probe of PIXEL_PROBE_POINTS) {
        const offset = probe.at(width, height);
        const point = { x: Math.round(canvas.rect.x + offset.x), y: Math.round(canvas.rect.y + offset.y) };
        if (point.x < 0 || point.y < 0 || point.x >= image.width || point.y >= image.height) {
            points.push({ name: probe.name, point, sampled: null, ok: false, reason: 'outside the screenshot' });
            continue;
        }
        const sampled = image.pixelAt(point.x, point.y);
        const matches = sampled[0] === expected[0] && sampled[1] === expected[1] && sampled[2] === expected[2];
        points.push({ name: probe.name, point, sampled: sampled.slice(0, 3), alpha: sampled[3], ok: matches });
    }

    const centre = points.find((entry) => entry.name === 'centre') || null;
    const failed = points.filter((entry) => !entry.ok);
    return {
        ok: failed.length === 0,
        reason: failed.length === 0
            ? 'the canvas holds the requested colour at its centre and all three corners'
            : 'the canvas holds a different colour at ' + failed.map((entry) => entry.name).join(', '),
        canvasRect: canvas.rect,
        centre: centre ? centre.point : null,
        expected,
        sampled: centre ? centre.sampled : null,
        alpha: centre ? centre.alpha : null,
        points,
    };
}

// Named canvas pixels, for a frame that draws REGIONS: the middle of a panel and the background under
// it are two facts about one drawing, and the centre+corners contract above can only state one colour.
//
// Coordinates are ENGINE-CANVAS pixels, exactly like PIXEL_PROBE_POINTS: the canvas is offset inside the
// page (the Emscripten shell draws a header above it), so a caller that named a window pixel would be
// testing the shell instead of the drawing.
async function sampleCanvasAt(pngPath, pageFacts, expectations) {
    const canvas = pageFacts && pageFacts.canvases && pageFacts.canvases[0];
    if (!canvas || !canvas.rect || canvas.rect.width <= 0 || canvas.rect.height <= 0) {
        return { ok: false, reason: 'the page reported no sized canvas to sample', canvasRect: null, points: [] };
    }
    const image = await decodePng(await fs.readFile(pngPath));
    const points = [];
    for (const expectation of expectations) {
        const point = {
            x: Math.round(canvas.rect.x + expectation.x),
            y: Math.round(canvas.rect.y + expectation.y),
        };
        const name = expectation.x + ',' + expectation.y;
        if (point.x < 0 || point.y < 0 || point.x >= image.width || point.y >= image.height) {
            points.push({ name, point, expected: expectation.rgb, sampled: null, ok: false, reason: 'outside the screenshot' });
            continue;
        }
        const sampled = image.pixelAt(point.x, point.y);
        const matches = sampled[0] === expectation.rgb[0] && sampled[1] === expectation.rgb[1] && sampled[2] === expectation.rgb[2];
        points.push({ name, point, expected: expectation.rgb, sampled: sampled.slice(0, 3), alpha: sampled[3], ok: matches });
    }
    const failed = points.filter((entry) => !entry.ok);
    return {
        ok: failed.length === 0,
        reason: failed.length === 0
            ? 'every named canvas pixel holds the colour the run asked for'
            : 'the canvas holds a different colour at ' + failed.map((entry) => entry.name).join(', '),
        canvasRect: canvas.rect,
        points,
    };
}

async function decodePng(buffer) {
    const zlib = await import('node:zlib');
    let offset = 8; // signature
    let width = 0;
    let height = 0;
    let bitDepth = 0;
    let colorType = 0;
    const idat = [];
    while (offset < buffer.length) {
        const length = buffer.readUInt32BE(offset);
        const type = buffer.toString('ascii', offset + 4, offset + 8);
        const data = buffer.subarray(offset + 8, offset + 8 + length);
        if (type === 'IHDR') {
            width = data.readUInt32BE(0);
            height = data.readUInt32BE(4);
            bitDepth = data[8];
            colorType = data[9];
            if (data[12] !== 0) throw new Error('interlaced PNG is not supported');
        } else if (type === 'IDAT') {
            idat.push(data);
        } else if (type === 'IEND') {
            break;
        }
        offset += 12 + length;
    }
    if (bitDepth !== 8 || (colorType !== 6 && colorType !== 2)) {
        throw new Error('expected an 8-bit RGB/RGBA PNG, got depth ' + bitDepth + ' type ' + colorType);
    }
    const channels = colorType === 6 ? 4 : 3;
    const raw = zlib.inflateSync(Buffer.concat(idat));
    const stride = width * channels;
    const pixels = Buffer.alloc(height * stride);

    // The five PNG row filters, applied in place.
    for (let y = 0; y < height; y += 1) {
        const filter = raw[y * (stride + 1)];
        const line = raw.subarray(y * (stride + 1) + 1, (y + 1) * (stride + 1));
        const out = pixels.subarray(y * stride, (y + 1) * stride);
        const prior = y > 0 ? pixels.subarray((y - 1) * stride, y * stride) : null;
        for (let x = 0; x < stride; x += 1) {
            const a = x >= channels ? out[x - channels] : 0;
            const b = prior ? prior[x] : 0;
            const c = prior && x >= channels ? prior[x - channels] : 0;
            let value = line[x];
            if (filter === 1) value += a;
            else if (filter === 2) value += b;
            else if (filter === 3) value += (a + b) >> 1;
            else if (filter === 4) {
                const p = a + b - c;
                const pa = Math.abs(p - a);
                const pb = Math.abs(p - b);
                const pc = Math.abs(p - c);
                value += (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
            }
            out[x] = value & 0xff;
        }
    }

    return {
        width,
        height,
        pixelAt(x, y) {
            const base = y * stride + x * channels;
            return [pixels[base], pixels[base + 1], pixels[base + 2], channels === 4 ? pixels[base + 3] : 255];
        },
    };
}

// Evaluated once at the stop instant: what the document actually looks like, plus the
// WebGL capability of THIS browser (environment evidence, not engine evidence).
function collectPageFacts() {
    const canvases = Array.from(document.querySelectorAll('canvas'));
    let webgl2 = false;
    let renderer = null;
    try {
        const probe = document.createElement('canvas');
        const gl = probe.getContext('webgl2');
        webgl2 = !!gl;
        if (gl) {
            const ext = gl.getExtension('WEBGL_debug_renderer_info');
            renderer = ext ? gl.getParameter(ext.UNMASKED_RENDERER_WEBGL) : gl.getParameter(gl.RENDERER);
        }
    } catch (error) { /* keep webgl2 false */ }
    const statusElement = document.getElementById('status');
    const outputElement = document.getElementById('output');
    return JSON.stringify({
        title: document.title,
        href: location.href,
        readyState: document.readyState,
        bodyText: (document.body ? document.body.innerText : '').slice(0, 4000),
        statusText: statusElement ? statusElement.textContent : null,
        outputText: outputElement ? outputElement.value : null,
        canvasCount: canvases.length,
        canvases: canvases.map((canvas) => ({
            width: canvas.width,
            height: canvas.height,
            clientWidth: canvas.clientWidth,
            clientHeight: canvas.clientHeight,
            // The canvas's own top-left on screen, so a screenshot pixel can be tied to a canvas
            // pixel instead of being guessed at.
            rect: (() => {
                const box = canvas.getBoundingClientRect();
                return { x: Math.round(box.x), y: Math.round(box.y), width: Math.round(box.width), height: Math.round(box.height) };
            })(),
        })),
        webgl2,
        renderer,
    });
}

async function main() {
    let options;
    try {
        options = parseArgs(process.argv.slice(2));
    } catch (error) {
        console.error('browser_harness: ' + error.message);
        process.exit(EXIT.usage);
    }

    const outDir = options.out;
    await fs.mkdir(outDir, { recursive: true });

    const entryFile = new URL(options.entry, 'http://placeholder/').pathname.slice(1);
    const entryPath = path.join(options.dir, entryFile);
    try {
        await fs.access(entryPath);
    } catch (error) {
        console.error('browser_harness: no entry document at ' + entryPath);
        console.error('browser_harness: build the wasm product first (see .agents/plan/opengl-backend/progress.md)');
        process.exit(EXIT.harness);
    }
    const chromePath = findChrome(options.chrome);
    if (!chromePath) {
        console.error('browser_harness: no Chrome/Chromium found; pass --chrome <path>');
        process.exit(EXIT.harness);
    }

    const lines = [];
    // Only what the engine or the browser printed may satisfy a marker. The harness's own
    // lines echo the marker text, and matching those would make every run "green".
    const printableText = [];
    const clock = { started: 0 };
    const record = (source, level, text, printable) => {
        const now = Date.now();
        const elapsedMs = clock.started === 0 ? 0 : now - clock.started;
        const cleaned = text.replace(ANSI_ESCAPE, '');
        lines.push({ t: elapsedMs, source, level, text: cleaned });
        if (printable) printableText.push(cleaned);
        console.log('[' + (elapsedMs / 1000).toFixed(3) + 's] ' + source + '/' + level + ': ' + cleaned);
    };

    const served = await startServer(options.dir, entryFile);
    const url = 'http://127.0.0.1:' + served.port + '/' + options.entry;

    const userDataDir = await fs.mkdtemp(path.join(os.tmpdir(), 'ya-web-harness-'));
    const [width, height] = options.windowSize.split('x').map(Number);
    const chromeArgs = [
        '--headless=new',
        '--remote-debugging-port=0',
        '--user-data-dir=' + userDataDir,
        '--no-first-run',
        '--no-default-browser-check',
        '--no-sandbox',
        '--disable-dev-shm-usage',
        '--disable-background-networking',
        '--disable-component-update',
        '--disable-sync',
        '--disable-extensions',
        '--mute-audio',
        '--hide-scrollbars',
        // Headless Chrome on a machine with no display rasterises in software, and newer
        // Chrome refuses to hand out WebGL at all without this flag.
        '--enable-unsafe-swiftshader',
        '--window-size=' + (Number.isFinite(width) ? width : 1280) + ',' + (Number.isFinite(height) ? height : 720),
        'about:blank',
    ];
    const chrome = spawn(chromePath, chromeArgs, { stdio: ['ignore', 'pipe', 'pipe'] });
    let chromeStderr = '';
    chrome.stderr.on('data', (chunk) => { chromeStderr += chunk.toString(); });

    let cdp = null;
    let sessionId = null;
    let stoppedBecause = 'timeout';
    let pageError = null;
    let markerSeen = false;
    const deadlineMs = Date.now() + options.timeoutSec * 1000;

    const cleanup = async () => {
        try { cdp?.close(); } catch (error) { /* ignore */ }
        try { chrome.kill('SIGKILL'); } catch (error) { /* ignore */ }
        await new Promise((resolve) => served.server.close(resolve));
        await fs.rm(userDataDir, { recursive: true, force: true }).catch(() => {});
    };

    const checkMarker = () => {
        if (markerSeen) return;
        if (options.markers.every((marker) => printableText.some((text) => text.includes(marker)))) markerSeen = true;
    };

    try {
        const { port: devToolsPort, wsPath } = await waitForDevToolsPort(userDataDir, Date.now() + 20000);
        // Chrome writes DevToolsActivePort just before its endpoint is accepting; a loaded
        // machine refuses the first attempt, which is not a harness failure.
        for (let attempt = 1; ; attempt += 1) {
            try {
                cdp = await Cdp.connect('ws://127.0.0.1:' + devToolsPort + wsPath, 20000);
                break;
            } catch (error) {
                if (attempt >= 10) throw error;
                await new Promise((resolve) => setTimeout(resolve, 500));
            }
        }
        record('harness', 'info', 'chrome: ' + chromePath + ' | devtools port ' + devToolsPort, false);

        const created = await cdp.send('Target.createTarget', { url: 'about:blank' });
        const attached = await cdp.send('Target.attachToTarget', { targetId: created.targetId, flatten: true });
        sessionId = attached.sessionId;

        await cdp.send('Runtime.enable', {}, sessionId);
        await cdp.send('Log.enable', {}, sessionId);
        await cdp.send('Page.enable', {}, sessionId);

        cdp.onEvent((message) => {
            if (message.method === 'Runtime.consoleAPICalled') {
                const text = (message.params.args || []).map(describeConsoleArg).join(' ');
                const type = message.params.type || 'log';
                record('page', type, text, true);
                if (type === 'error' && /startup failed|Failed to load module|\[abort\]|engine exited with code [1-9]|The engine failed to start/.test(text)) {
                    if (pageError === null) pageError = text;
                }
                checkMarker();
                return;
            }
            if (message.method === 'Log.entryAdded') {
                const entry = message.params.entry;
                record('cdp', entry.level || 'info', (entry.source ? entry.source + ': ' : '') + (entry.text || ''), true);
                checkMarker();
                return;
            }
            if (message.method === 'Runtime.exceptionThrown') {
                const details = message.params.exceptionDetails;
                const text = (details && details.exception && details.exception.description) || (details && details.text) || 'exception';
                record('cdp', 'exception', text, true);
                checkMarker();
                if (pageError === null) pageError = text;
            }
        });

        clock.started = Date.now();
        const pageUrl = options.frames > 0
            ? url + (url.includes('?') ? '&' : '?') + 'frames=' + options.frames
            : url;
        record('harness', 'info', 'serve ' + options.dir + ' -> ' + pageUrl, false);
        record('harness', 'info', 'markers ' + JSON.stringify(options.markers) + ' | timeout ' + options.timeoutSec + 's', false);
        await cdp.send('Page.navigate', { url: pageUrl }, sessionId);

        // The stop condition: a marker the engine prints, or an uncaught exception, or the
        // budget running out. No fixed sleeps participate in correctness.
        let loopExit = 'timeout';
        for (;;) {
            if (markerSeen) { loopExit = 'marker'; break; }
            if (pageError !== null && options.stopOnPageError) { loopExit = 'page-error'; break; }
            if (Date.now() >= deadlineMs) { loopExit = 'timeout'; break; }
            await new Promise((resolve) => setTimeout(resolve, 25));
        }
        // Record the stop trigger. Exceptions arriving during evidence collection still
        // invalidate success: a rendered frame followed by broken teardown is a failed run.
        stoppedBecause = markerSeen ? 'marker' : loopExit;

        // Everything below is evidence, not control flow: the document at the instant the
        // run stopped, and the WebGL capability of this browser.
        //
        // Each of these is TIMED. A renderer busy with a running wasm frame can leave a CDP call pending forever,
        // and an evidence step that never returns turns a finished run into a harness with no artefacts at all --
        // which is exactly what happened when the engine started running past the old stop point. Evidence is
        // best-effort by design; the STOP REASON and the console log are not, and they are written regardless.
        const evidence = { pageFacts: false, screenshot: false };
        const factsResult = await withTimeout(cdp.send('Runtime.evaluate', {
            expression: '(' + collectPageFacts.toString() + ')()',
            returnByValue: true,
        }, sessionId), EVIDENCE_TIMEOUT_MS, null, 'page facts');
        let pageFacts = {};
        if (factsResult) {
            try {
                pageFacts = JSON.parse(factsResult.result.value);
                evidence.pageFacts = true;
            } catch (error) { /* leave empty */ }
        }

        const screenshot = await withTimeout(cdp.send('Page.captureScreenshot', { format: 'png' }, sessionId),
                                             EVIDENCE_TIMEOUT_MS, null, 'screenshot');
        if (screenshot) {
            await fs.writeFile(path.join(outDir, 'screenshot.png'), Buffer.from(screenshot.data, 'base64'));
            evidence.screenshot = true;
        }

        // Pixel assertion, when the caller named a colour. The sample point is the ENGINE'S canvas --
        // its on-screen rect from the page facts -- not the middle of the browser window, which also
        // contains the Emscripten shell around it. Reading the value back out of the PNG keeps the
        // claim checkable: this is the same file a reader opens.
        let pixelProbe = null;
        if (options.expectCentre) {
            pixelProbe = await sampleCanvasPoints(path.join(outDir, 'screenshot.png'), pageFacts, options.expectCentre);
            // One line per sampled point: a failing corner must be visible without opening summary.json.
            for (const point of pixelProbe.points) {
                console.log('pixel: ' + point.name + ' ' + JSON.stringify(point.point) +
                    ' sampled ' + JSON.stringify(point.sampled) +
                    ' expected ' + JSON.stringify(pixelProbe.expected) +
                    ' -> ' + (point.ok ? 'PASS' : 'FAIL'));
            }
            if (!pixelProbe.ok) {
                console.log('pixel: FAIL -- ' + pixelProbe.reason);
            }
        }

        // Named points, when the scene draws regions rather than one colour. Same file, same decoder, and
        // the same rule: a named colour that the canvas does not hold is a failed run.
        let pointProbe = null;
        if (options.expectPoints.length > 0) {
            pointProbe = await sampleCanvasAt(path.join(outDir, 'screenshot.png'), pageFacts, options.expectPoints);
            for (const point of pointProbe.points) {
                console.log('point: ' + point.name + ' ' + JSON.stringify(point.point) +
                    ' sampled ' + JSON.stringify(point.sampled) +
                    ' expected ' + JSON.stringify(point.expected) +
                    ' -> ' + (point.ok ? 'PASS' : 'FAIL'));
            }
            if (!pointProbe.ok) {
                console.log('point: FAIL -- ' + pointProbe.reason);
            }
        }

        const markersSeen = options.markers.filter((marker) => printableText.some((text) => text.includes(marker)));
        let exitCode = stoppedBecause === 'marker'
            ? (markersSeen.length === options.markers.length ? EXIT.ok : EXIT.timeout)
            : stoppedBecause === 'timeout' ? EXIT.timeout : EXIT.pageError;

        // Teardown can fail after the frame marker. Any observed exception wins over success.
        if (pageError !== null) {
            stoppedBecause = "page-error";
            exitCode = EXIT.pageError;
        }

        // A failed pixel assertion is a failed run, not a note: the whole point of naming the colour is
        // that a run whose canvas holds something else must not report success. The verdict is applied
        // HERE, before the record of the run is written, so summary.json and the process exit code cannot
        // disagree -- they did when this lived after the write: the summary said ok while the run exited
        // with the mismatch code, and the two-record disagreement read as a probe failure.
        if ((pixelProbe && !pixelProbe.ok) || (pointProbe && !pointProbe.ok)) {
            exitCode = EXIT.pixelMismatch;
        }

        const summary = {
            url,
            chrome: chromePath,
            entryDir: options.dir,
            entry: options.entry,
            markers: options.markers,
            markersSeen,
            stoppedBecause,
            exitCode,
            firstPageError: pageError,
            elapsedMs: Date.now() - clock.started,
            consoleLines: lines.length,
            engineLines: lines.filter((line) => line.source === 'page').length,
            requests: served.requests,
            pageFacts,
            pixelProbe,
            pointProbe,
            artefacts: {
                console: path.join(outDir, 'console.log'),
                summary: path.join(outDir, 'summary.json'),
                screenshot: path.join(outDir, 'screenshot.png'),
            },
            chromeStderrTail: chromeStderr.slice(-2000),
        };
        await fs.writeFile(path.join(outDir, 'console.log'),
            lines.map((line) => (line.t / 1000).toFixed(3) + 's\t' + line.source + '/' + line.level + '\t' + line.text).join('\n') + '\n');
        await fs.writeFile(path.join(outDir, 'summary.json'), JSON.stringify(summary, null, 2) + '\n');

        // A short, greppable verdict on stdout as well: CI should not have to parse JSON.
        console.log('--- harness verdict ---');

        console.log('stop: ' + stoppedBecause + ' after ' + (summary.elapsedMs / 1000).toFixed(2) + 's');
        console.log('markers seen: ' + JSON.stringify(markersSeen));
        console.log('engine lines: ' + summary.engineLines + ' | total console lines: ' + summary.consoleLines);
        if (pageError) console.log('first page error: ' + pageError.split('\n')[0]);
        console.log('artefacts: ' + outDir);
        console.log('exit: ' + exitCode);

        await cleanup();
        process.exit(exitCode);
    } catch (error) {
        record('harness', 'error', error.message, false);
        await fs.writeFile(path.join(outDir, 'console.log'),
            lines.map((line) => (line.t / 1000).toFixed(3) + 's\t' + line.source + '/' + line.level + '\t' + line.text).join('\n') + '\n').catch(() => {});
        await fs.writeFile(path.join(outDir, 'summary.json'), JSON.stringify({
            url,
            failure: error.message,
            exitCode: EXIT.harness,
            elapsedMs: clock.started === 0 ? 0 : Date.now() - clock.started,
            chromeStderrTail: chromeStderr.slice(-2000),
        }, null, 2) + '\n').catch(() => {});
        console.error('browser_harness: ' + error.message);
        await cleanup();
        process.exit(EXIT.harness);
    }
}

await main();
