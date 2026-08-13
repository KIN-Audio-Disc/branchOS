/**
 * KIN local fork patch — "resume-bg" for @tintinweb/pi-subagents.
 *
 * Bug: the Agent tool's resume branch ignores `runInBackground` — it awaits
 * `manager.resume()` to completion, blocking the caller session in "Working…"
 * even with run_in_background: true. Verified against 0.15.0 (latest);
 * we fork locally rather than waiting on upstream.
 *
 * Fix: when runInBackground is set, fire-and-forget the resume (without the
 * tool-call abort signal, which fires the moment the tool returns) and emit
 * the settle event ourselves — manager.resume() does not call the manager's
 * onSettled callback, so without this the subagents:completed/failed events
 * (lock release, notifications) would never fire.
 *
 * Usage (idempotent — safe to re-run after any `npm ci`):
 *   node .pi/patches/resume-bg.mjs
 */
import * as fs from "node:fs";
import * as path from "node:path";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const INDEX = path.resolve(here, "..", "npm", "node_modules", "@tintinweb", "pi-subagents", "dist", "index.js");

const MARKER = "// [KIN-PATCH resume-bg]";
const ANCHOR = "const record = await manager.resume(params.resume, params.prompt, signal);";

const INSERT = [
	"\t\t\t\t// [KIN-PATCH resume-bg] honor runInBackground: return immediately; the completion",
	"\t\t\t\t// emits the settle event (manager.resume does not call onSettled). The tool's",
	"\t\t\t\t// abort signal must not be passed — it fires when the tool call returns.",
	"\t\t\t\tif (runInBackground) {",
	"\t\t\t\t\tmanager.resume(params.resume, params.prompt, undefined)",
	"\t\t\t\t\t\t.then((record) => {",
	"\t\t\t\t\t\t\tif (!record) return;",
	'\t\t\t\t\t\t\tconst isError = record.status === "error" || record.status === "stopped" || record.status === "aborted";',
	'\t\t\t\t\t\t\tpi.events.emit(isError ? "subagents:failed" : "subagents:completed", buildEventData(record));',
	"\t\t\t\t\t\t})",
	"\t\t\t\t\t\t.catch(() => {});",
	'\t\t\t\t\treturn textResult(`Agent "${params.resume}" resumed in the background — completion will be notified.`);',
	"\t\t\t\t}",
	"\t\t\t\t" + ANCHOR,
].join("\n");

if (!fs.existsSync(INDEX)) {
	console.error(`package not found at ${INDEX} — run 'npm install' in .pi/npm first`);
	process.exit(1);
}
const src = fs.readFileSync(INDEX, "utf8");
if (src.includes(MARKER)) {
	console.log("resume-bg patch already applied — nothing to do.");
	process.exit(0);
}
if (!src.includes(ANCHOR)) {
	console.error(`anchor line not found — package version changed? Refuse to blind-patch.`);
	process.exit(1);
}
const patched = src.replace(ANCHOR, INSERT);
fs.writeFileSync(INDEX, patched);
console.log("resume-bg patch applied to @tintinweb/pi-subagents dist/index.js");
