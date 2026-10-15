/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * serve.mjs — zero-dependency static server for the KIN sketch host.
 * Run from the repo root:  node platform/web/serve.mjs
 * Serves the whole tree (so ?wasm= can point at any built sketch) with the
 * correct MIME for .wasm, and prints the URL to open.
 */
import http from 'node:http';
import fs from 'node:fs/promises';
import path from 'node:path';

const ROOT = process.cwd();

function opt(name, fallback) {
    const i = process.argv.indexOf(name);
    if (i >= 0 && i + 1 < process.argv.length) {
        return process.argv[i + 1];
    }
    const eq = process.argv.find((a) => a.startsWith(name + '='));
    if (eq) {
        return eq.slice(name.length + 1);
    }
    return fallback;
}

const port = Number(opt('--port', process.env.PORT || '8123'));
const wasm = opt('--wasm', '/sketches/blank/sketch.wasm');

const MIME = {
    '.html': 'text/html; charset=utf-8',
    '.js': 'text/javascript; charset=utf-8',
    '.mjs': 'text/javascript; charset=utf-8',
    '.wasm': 'application/wasm',
    '.json': 'application/json; charset=utf-8',
    '.svg': 'image/svg+xml',
    '.css': 'text/css; charset=utf-8',
    '.c': 'text/plain; charset=utf-8',
    '.h': 'text/plain; charset=utf-8',
    '.txt': 'text/plain; charset=utf-8',
};

const server = http.createServer(async (req, res) => {
    try {
        const url = new URL(req.url, 'http://x');
        let file = path.normalize(decodeURIComponent(url.pathname)).replace(/^\//, '');
        file = path.join(ROOT, file);
        if (!file.startsWith(ROOT)) {
            res.writeHead(403);
            res.end('forbidden');
            return;
        }
        let stat;
        try {
            stat = await fs.stat(file);
        } catch {
            res.writeHead(404);
            res.end('not found');
            return;
        }
        if (stat.isDirectory()) {
            file = path.join(file, 'index.html');
            try {
                stat = await fs.stat(file);
            } catch {
                res.writeHead(404);
                res.end('not found');
                return;
            }
        }
        res.writeHead(200, {
            'Content-Type': MIME[path.extname(file).toLowerCase()] || 'application/octet-stream',
            'Content-Length': stat.size,
            'Cross-Origin-Opener-Policy': 'same-origin',
            'Cross-Origin-Embedder-Policy': 'require-corp',
        });
        ;(await fs.open(file, 'r')).createReadStream().pipe(res);
    } catch (e) {
        res.writeHead(500);
        res.end(String(e?.message ?? e));
    }
});

server.listen(port, '127.0.0.1', () => {
    const wasmParam = wasm.startsWith('/') ? wasm : '/' + wasm;
    console.log(`KIN sketch host: http://localhost:${port}/platform/web/index.html?wasm=${wasmParam}`);
});
