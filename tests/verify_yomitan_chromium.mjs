import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { spawn } from 'node:child_process';

const WS = path.resolve('artifacts/file_generation/ttl=63d/intermediate/YomiTanDesktop_WebSample');
const YOMITAN_DIR = path.join(WS, 'yomitan');
const SHIM_CODE = fs.readFileSync(path.join(YOMITAN_DIR, 'desktop/yomitan-desktop-shim.js'), 'utf8');
const OUT_DIR = path.join(WS, 'tests/screenshots');
fs.mkdirSync(OUT_DIR, { recursive: true });

const MIME = {
    '.html': 'text/html; charset=utf-8',
    '.js': 'application/javascript; charset=utf-8',
    '.mjs': 'application/javascript; charset=utf-8',
    '.css': 'text/css; charset=utf-8',
    '.json': 'application/json; charset=utf-8',
    '.png': 'image/png',
    '.svg': 'image/svg+xml',
    '.woff2': 'font/woff2',
    '.wasm': 'application/wasm',
    '.ico': 'image/x-icon',
    '.txt': 'text/plain; charset=utf-8'
};

// Minimal static server mirroring WebView2 SetVirtualHostNameToFolderMapping
const server = http.createServer((req, res) => {
    const urlPath = decodeURIComponent((req.url || '/').split('?')[0]);
    const filePath = path.join(YOMITAN_DIR, urlPath === '/' ? 'desktop/desktop-shell.html' : urlPath);
    if (!filePath.startsWith(YOMITAN_DIR) || !fs.existsSync(filePath) || fs.statSync(filePath).isDirectory()) {
        res.writeHead(404);
        res.end('Not found: ' + urlPath);
        return;
    }
    const ext = path.extname(filePath).toLowerCase();
    res.writeHead(200, { 'Content-Type': MIME[ext] || 'application/octet-stream' });
    fs.createReadStream(filePath).pipe(res);
});

await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
const port = server.address().port;
const baseUrl = `http://localhost:${port}`;
console.log('Static server listening at', baseUrl);

const debugPort = 19222 + Math.floor(Math.random() * 1000);
const userDataDir = path.join(WS, 'tests/chrome_profile');
fs.rmSync(userDataDir, { recursive: true, force: true });
fs.mkdirSync(userDataDir, { recursive: true });

const chrome = spawn('/usr/bin/chromium', [
    '--headless=new',
    '--no-sandbox', '--no-proxy-server',
    '--disable-gpu',
    '--disable-dev-shm-usage',
    `--remote-debugging-port=${debugPort}`,
    `--user-data-dir=${userDataDir}`,
    '--window-size=1280,820',
    'about:blank'
], { stdio: ['ignore', 'pipe', 'pipe'], env: { ...process.env, http_proxy: '', https_proxy: '', HTTP_PROXY: '', HTTPS_PROXY: '', ALL_PROXY: '', all_proxy: '' } });

async function waitForDevTools() {
    for (let i = 0; i < 40; i++) {
        try {
            const r = await fetch(`http://127.0.0.1:${debugPort}/json/list`);
            if (r.ok) return await r.json();
        } catch (_) {}
        await new Promise((r) => setTimeout(r, 200));
    }
    throw new Error('Chromium DevTools did not start');
}

// Simple WebSocket CDP client using Node 18 built-in / raw RFC6455 or global WebSocket?
// Check if globalThis.WebSocket exists; if not, use tiny RFC6455 client over net.connect
import net from 'node:net';
import crypto from 'node:crypto';

class SimpleCdp {
    constructor(wsUrl) {
        this.wsUrl = new URL(wsUrl);
        this.seq = 1;
        this.pending = new Map();
        this.events = [];
    }
    connect() {
        return new Promise((resolve, reject) => {
            this.sock = net.connect(Number(this.wsUrl.port), this.wsUrl.hostname, () => {
                const key = crypto.randomBytes(16).toString('base64');
                this.sock.write(
                    `GET ${this.wsUrl.pathname}${this.wsUrl.search} HTTP/1.1\r\n` +
                    `Host: ${this.wsUrl.host}\r\n` +
                    `Upgrade: websocket\r\n` +
                    `Connection: Upgrade\r\n` +
                    `Sec-WebSocket-Key: ${key}\r\n` +
                    `Sec-WebSocket-Version: 13\r\n\r\n`
                );
            });
            let upgraded = false;
            let buf = Buffer.alloc(0);
            this.sock.on('data', (chunk) => {
                buf = Buffer.concat([buf, chunk]);
                if (!upgraded) {
                    const idx = buf.indexOf('\r\n\r\n');
                    if (idx === -1) return;
                    upgraded = true;
                    buf = buf.subarray(idx + 4);
                    resolve();
                }
                while (buf.length >= 2) {
                    const b0 = buf[0], b1 = buf[1];
                    const opcode = b0 & 0x0f;
                    let len = b1 & 0x7f;
                    let off = 2;
                    if (len === 126) { if (buf.length < 4) break; len = buf.readUInt16BE(2); off = 4; }
                    else if (len === 127) { if (buf.length < 10) break; len = Number(buf.readBigUInt64BE(2)); off = 10; }
                    if (buf.length < off + len) break;
                    const payload = buf.subarray(off, off + len);
                    buf = buf.subarray(off + len);
                    if (opcode === 1) {
                        const msg = JSON.parse(payload.toString('utf8'));
                        if (msg.id && this.pending.has(msg.id)) {
                            const { res, rej } = this.pending.get(msg.id);
                            this.pending.delete(msg.id);
                            if (msg.error) rej(new Error(JSON.stringify(msg.error)));
                            else res(msg.result);
                        } else if (msg.method) {
                            this.events.push(msg);
                        }
                    }
                }
            });
            this.sock.on('error', reject);
        });
    }
    send(method, params = {}) {
        const id = this.seq++;
        const text = JSON.stringify({ id, method, params });
        const payload = Buffer.from(text, 'utf8');
        const mask = crypto.randomBytes(4);
        let hdr;
        if (payload.length < 126) {
            hdr = Buffer.alloc(6);
            hdr[0] = 0x81; hdr[1] = 0x80 | payload.length;
            mask.copy(hdr, 2);
        } else if (payload.length < 65536) {
            hdr = Buffer.alloc(8);
            hdr[0] = 0x81; hdr[1] = 0x80 | 126;
            hdr.writeUInt16BE(payload.length, 2);
            mask.copy(hdr, 4);
        } else {
            hdr = Buffer.alloc(14);
            hdr[0] = 0x81; hdr[1] = 0x80 | 127;
            hdr.writeBigUInt64BE(BigInt(payload.length), 2);
            mask.copy(hdr, 10);
        }
        const masked = Buffer.alloc(payload.length);
        for (let i = 0; i < payload.length; i++) masked[i] = payload[i] ^ mask[i & 3];
        this.sock.write(Buffer.concat([hdr, masked]));
        return new Promise((res, rej) => this.pending.set(id, { res, rej }));
    }
    close() { try { this.sock.end(); } catch (_) {} }
}

try {
    const targets = await waitForDevTools();
    const pageTarget = targets.find((t) => t.type === 'page');
    const cdp = new SimpleCdp(pageTarget.webSocketDebuggerUrl);
    await cdp.connect();

    await cdp.send('Page.enable');
    await cdp.send('Runtime.enable');
    await cdp.send('Page.addScriptToEvaluateOnNewDocument', { source: SHIM_CODE });

    console.log('Navigating to desktop-shell.html...');
    await cdp.send('Page.navigate', { url: `${baseUrl}/desktop/desktop-shell.html` });
    await new Promise((r) => setTimeout(r, 3500));

    const status = await cdp.send('Runtime.evaluate', {
        expression: `JSON.stringify({
            href: location.href, title: document.title, body: document.body?.innerText?.slice(0,200), backendPill: document.getElementById('pill-backend')?.textContent,
            hasBackend: !!window.__YOMITAN_BACKEND_INSTANCE__,
            searchLoaded: document.getElementById('frame-search')?.contentDocument?.documentElement?.dataset?.loaded || null,
            diagLog: document.getElementById('diag-log')?.textContent
        })`,
        returnByValue: true
    });
    console.log('SHELL STATUS:', status.result.value);

    // Screenshot 1: Main Shell (Search tab with 100% real Yomitan search.html)
    const shot1 = await cdp.send('Page.captureScreenshot', { format: 'png' });
    fs.writeFileSync(path.join(OUT_DIR, 'desktop_shell_search.png'), Buffer.from(shot1.data, 'base64'));

    // Switch to Settings tab and wait for real Yomitan settings.html to load
    await cdp.send('Runtime.evaluate', {
        expression: `document.querySelector('[data-tab="settings"]').click()`,
        returnByValue: true
    });
    await new Promise((r) => setTimeout(r, 2000));
    const shot2 = await cdp.send('Page.captureScreenshot', { format: 'png' });
    fs.writeFileSync(path.join(OUT_DIR, 'desktop_shell_settings.png'), Buffer.from(shot2.data, 'base64'));

    // Switch to Desktop OCR & Tray tab
    await cdp.send('Runtime.evaluate', {
        expression: `document.querySelector('[data-tab="ocr"]').click()`,
        returnByValue: true
    });
    await new Promise((r) => setTimeout(r, 600));
    const shot3 = await cdp.send('Page.captureScreenshot', { format: 'png' });
    fs.writeFileSync(path.join(OUT_DIR, 'desktop_shell_ocr.png'), Buffer.from(shot3.data, 'base64'));

    // Collect any console exceptions
    const exceptions = cdp.events.filter((e) => e.method === 'Runtime.exceptionThrown');
    const logs = cdp.events.filter(e => e.method === 'Runtime.consoleAPICalled'); console.log('CONSOLE LOGS:', logs.map(l => l.params.type + ': ' + (l.params.args||[]).map(a => a.value || a.description).join(' '))); console.log('JS EXCEPTIONS COUNT:', exceptions.length);
    for (const ex of exceptions.slice(0, 10)) {
        console.log('EXCEPTION:', JSON.stringify(ex.params.exceptionDetails));
    }

    cdp.close();
} finally {
    chrome.kill('SIGKILL');
    server.close();
    fs.rmSync(userDataDir, { recursive: true, force: true });
}
