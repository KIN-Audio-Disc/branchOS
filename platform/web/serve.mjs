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
import { fileURLToPath } from 'node:url';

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

/*
 * Containment without the bare-prefix hole: a sibling such as
 * AP510DL_TEMPLATE-evil shares the string prefix of ROOT but is not inside
 * it. path.relative answers "inside" exactly (empty or non-.. relative),
 * with the separator boundary built in.
 */
export function isInsideRoot(absPath, root = ROOT) {
    const rel = path.relative(root, absPath);
    return rel === '' || (!rel.startsWith('..') && !path.isAbsolute(rel));
}

/*
 * Pure URL-to-file mapping for tests: decodes, normalises, joins, then
 * enforces containment. Returns { file } or { status, body } where status
 * is 400 for a malformed escape (no exception text disclosed) or 403 for
 * an escape attempt. Direct `..` stays blocked: normalize collapses it and
 * the relative check refuses anything that climbs out.
 */
export function resolveRequestPath(pathname, root = ROOT) {
    let decoded;
    try {
        decoded = decodeURIComponent(pathname);
    } catch {
        return { status: 400, body: 'bad request' };
    }
    const rel = path.normalize(decoded).replace(/^\//, '');
    const file = path.join(root, rel);
    if (!isInsideRoot(file, root)) {
        return { status: 403, body: 'forbidden' };
    }
    return { file };
}

/*
 * Symlink containment: fs.stat follows links, so a link inside the tree
 * pointing at $HOME (or anywhere outside) would otherwise be served.
 * Resolve to the real path and re-apply the inside check; anything
 * resolving outside is refused. Returns true when the path must be refused.
 */
export async function resolvesOutsideRoot(absPath, root = ROOT) {
    let real;
    try {
        real = await fs.realpath(absPath);
    } catch {
        return false;
    }
    let realRoot;
    try {
        realRoot = await fs.realpath(root);
    } catch {
        realRoot = root;
    }
    return !isInsideRoot(real, realRoot);
}

const server = http.createServer(async (req, res) => {
    try {
        const url = new URL(req.url, 'http://x');
        const mapped = resolveRequestPath(url.pathname);
        if (mapped.status) {
            res.writeHead(mapped.status);
            res.end(mapped.body);
            return;
        }
        let file = mapped.file;
        if (await resolvesOutsideRoot(file)) {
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
            if (!isInsideRoot(file) || (await resolvesOutsideRoot(file))) {
                res.writeHead(403);
                res.end('forbidden');
                return;
            }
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
        res.end('internal error');
    }
});

const isMain =
    process.argv[1] &&
    path.resolve(process.argv[1]) === fileURLToPath(import.meta.url);
if (isMain) {
    server.listen(port, '127.0.0.1', () => {
        const wasmParam = wasm.startsWith('/') ? wasm : '/' + wasm;
        console.log(`KIN sketch host: http://localhost:${port}/platform/web/index.html?wasm=${wasmParam}`);
    });
}

export { server };
