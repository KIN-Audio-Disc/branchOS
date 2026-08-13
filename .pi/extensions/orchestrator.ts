/**
 * KIN Orchestrator companion extension.
 *
 * Sits on top of @tintinweb/pi-subagents (the agent machinery) and adds the
 * KIN workflow layer:
 *
 *  1. `dispatch` — spawn a project subagent with a STRUCTURED CONTRACT
 *     (creates / modifies / locks / excludes / deliverables), optional
 *     workflow templates (docs | evidence | code | audit | review), and a
 *     hard-fail envelope: any failure surfaces as an explicit report with
 *     status, error, partial output, and deliverables verification.
 *  2. `lsp` — clangd/ruff diagnostics on demand (main session).
 *  3. Auto-LSP watcher — clangd on any .c/.h write in the repo.
 *  4. Failure listener — `subagents:failed` events push a structured
 *     <task-failure> message (rendered via the task-failure renderer) so a
 *     failing background agent is never silent.
 *  5. Auto-continuation — a background agent that exhausts its turn budget
 *     mid-task is re-spawned in the background with a doubled cap and its
 *     locks transferred (reported as `task-continued`), never as a failure.
 *  6. Custom compaction — context summarization is offloaded to the fast
 *     `opencode-go/deepseek-v4-flash` model instead of the main
 *     orchestrator model, and any `/compact <instructions>` focus text is
 *     threaded through to the summarizer (falls back to default compaction
 *     if the fallback model is unavailable or summarization fails).
 *
 * Foreground dispatch waits for the terminal event with a timeout; on timeout
 * or user abort the agent CONTINUES in background and the result reports its
 * id. Background dispatch returns immediately and the subagents extension's
 * own completion notifications take over.
 *
 * Contract assumptions, verified against @tintinweb/pi-subagents@0.15.0:
 *  - RPC: `subagents:rpc:{ping,spawn}` with per-request reply envelopes
 *    `{success, data?|error?}` on `<channel>:reply:<requestId>`; PROTOCOL_VERSION 2.
 *  - Terminal events `subagents:completed` | `subagents:failed` carry
 *    {id, type, description, result?, error?, status, toolUses?, durationMs?, tokens?}.
 *    status ∈ {completed, steered} → completed event; {error, stopped, aborted} →
 *    failed event; any other terminal status is treated as a failure by us.
 *  - Foreground spawns (isBackground: false) are marked resultConsumed by the
 *    package (agent-manager.ts), which suppresses its own "agent finished"
 *    nudge — the inline dispatch result is the only report. After an
 *    aborted/timed-out wait the agent is still foreground-owned, so success
 *    must be polled via get_subagent_result; failures surface through our
 *    task-failure listener once ownership is released.
 *  - Transcripts stream to
 *    {tmpdir}/pi-subagents-{uid}/{encoded-cwd}/{sessionId}/tasks/{agentId}.output
 *    (output-file.ts createOutputFilePath) — not a repo-relative path.
 */

import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { execFile } from "node:child_process";
import { randomUUID } from "node:crypto";
import type { ExtensionAPI } from "@earendil-works/pi-coding-agent";
import { CONFIG_DIR_NAME, convertToLlm, parseFrontmatter, serializeConversation } from "@earendil-works/pi-coding-agent";
import { Text } from "@earendil-works/pi-tui";
import { Type } from "typebox";

const RPC_READY_TIMEOUT_MS = 5000;
const RPC_REPLY_TIMEOUT_MS = 15000;
const DEFAULT_WAIT_TIMEOUT_S = 900;
const EXPECTED_PROTOCOL_VERSION = 2;

// Terminal statuses the package routes to subagents:failed (dist/index.js).
const ERROR_STATUSES = new Set(["error", "stopped", "aborted"]);
// Terminal statuses routed to subagents:completed. Anything else that reaches
// the terminal is treated as a failure, so a new upstream status never
// silently becomes a success.
const SUCCESS_STATUSES = new Set(["completed", "steered"]);

// ---------------------------------------------------------------------------
// Agent discovery (project agents only — this harness serves this project)
// ---------------------------------------------------------------------------

interface ProjectAgent {
	name: string;
	description: string;
	filePath: string;
	maxTurns?: number;
}

function loadProjectAgents(cwd: string): ProjectAgent[] {
	const dir = path.join(cwd, CONFIG_DIR_NAME, "agents");
	const agents: ProjectAgent[] = [];
	let entries: fs.Dirent[];
	try {
		entries = fs.readdirSync(dir, { withFileTypes: true });
	} catch {
		return agents;
	}
	for (const entry of entries) {
		if (!entry.name.endsWith(".md")) continue;
		if (!entry.isFile() && !entry.isSymbolicLink()) continue;
		const filePath = path.join(dir, entry.name);
		let content: string;
		try {
			content = fs.readFileSync(filePath, "utf-8");
		} catch {
			continue;
		}
		const { frontmatter } = parseFrontmatter<Record<string, string>>(content);
		if (!frontmatter.name && !frontmatter.description) continue;
		const rawTurns = frontmatter.max_turns;
		const maxTurns = rawTurns !== undefined && rawTurns !== "" ? Number(rawTurns) : undefined;
		agents.push({
			name: frontmatter.name ?? entry.name.replace(/\.md$/, ""),
			description: frontmatter.description ?? "",
			filePath,
			...(Number.isFinite(maxTurns as number) && maxTurns ? { maxTurns } : {}),
		});
	}
	return agents.sort((a, b) => a.name.localeCompare(b.name));
}

// ---------------------------------------------------------------------------
// Contract → prompt
// ---------------------------------------------------------------------------

interface Contract {
	creates?: string[];
	modifies?: string[];
	locks?: string[];
	excludes?: string[];
	deliverables?: string[];
}

function buildDispatchPrompt(task: string, contract: Contract): string {
	const lines: string[] = [];
	lines.push("## Dispatch contract");
	lines.push(`Task: ${task}`);
	const field = (label: string, values?: string[]) => {
		if (values && values.length > 0) lines.push(`${label}: ${values.join(", ")}`);
	};
	field("Creates", contract.creates);
	field("Modifies", contract.modifies);
	field("Locks", contract.locks);
	field("Excludes", contract.excludes);
	field("Deliverables", contract.deliverables);
	lines.push(
		"Honor the contract exactly: only files listed in creates/modifies may be written. " +
			"If the task fails or you cannot complete it, end your final message with: " +
			"FAILED <error-code> — completed / blocked by / remains. Never end silently.",
	);
	return lines.join("\n");
}

// ---------------------------------------------------------------------------
// Module state
// ---------------------------------------------------------------------------

let rpcReady = false;
let readyResolvers: Array<() => void> = [];
/** agentIds currently owned by an in-flight foreground dispatch wait. */
const pendingForeground = new Set<string>();
/** One-shot guard: a failed agent is reported exactly once, order-independent. */
const failureClaims = new Set<string>();
/** lock string → holder currently owning it (single-writer enforcement). */
const heldLocks = new Map<string, string>();
/** Active foreground wait timers, so session shutdown can clear them. */
const activeWaitTimers = new Set<NodeJS.Timeout>();
const unsubscribers: Array<() => void> = [];

// --- Auto-continuation of turn-limited background agents -------------------
// A background agent that exhausts its turn budget mid-task is not a
// failure: it made progress and simply ran out of turns. On subagents:failed
// with status "aborted", the harness spawns a fresh background continuation
// with a doubled cap, transfers the contract locks to it, and reports the
// continuation instead of a failure. (The package's Agent-tool resume is
// blocking and ignores run_in_background — verified against
// @tintinweb/pi-subagents@0.15.0 — so continuation-by-re-dispatch is the
// non-blocking path.)
const MAX_CONTINUATIONS = 2;

// Canned dispatch workflow preambles: named templates remove the need to
// re-write the same task-shape rules on every dispatch. The task text stays
// caller-specific; the template only prepends workflow rules.
const DISPATCH_TEMPLATES: Record<string, string> = {
	docs: [
		"DOCS-ONLY task — no code, build, or test changes.",
		"Cite file:line for every claim; prefer file+symbol refs over bare line numbers (they drift).",
		"At the end run `git status --short` and report exactly which files changed — it must be only the contract files.",
	].join(" "),
	evidence: [
		"EVIDENCE task — every claim needs a citeable source (address, xref, decompile, call graph, or file:line).",
		"If you cannot verify something, say so explicitly and leave it open — never guess.",
		"Consult docs/AUDIT_2026-08-13.md and the relevant BLE/RE docs first when they bear on the question.",
	].join(" "),
	code: [
		"CODE task — after editing each file, keep format-check green via bash (subagents have no `lsp` tool):",
		"run `.venv/bin/clang-format -i <file>` for C/C++ and `.venv/bin/ruff check --fix <file> && .venv/bin/ruff format <file>` for Python",
		"(or `make format-check` at the end), then run the relevant tests (`make test`, plus `make test-c-gcc` for C host-parity)",
		"and report results. Never run J-Link targets; never commit.",
	].join(" "),
	audit: [
		"AUDIT task — report findings with evidence and severity (HIGH/MED/LOW); create the report file per the contract.",
		"Do not fix silently — findings first, fixes only if the contract says so.",
	].join(" "),
	review: [
		"REVIEW task — read-only; report issues with file:line and a suggested fix for each; do not edit files.",
	].join(" "),
};

function applyTemplate(task: string, template: string | undefined): string {
	if (!template) return task;
	const preamble = DISPATCH_TEMPLATES[template];
	if (!preamble) {
		throw new Error(
			`Unknown dispatch template "${template}". Available: ${Object.keys(DISPATCH_TEMPLATES).join(", ")}`,
		);
	}
	return `${preamble}\n\n---\n\n${task}`;
}

interface DispatchMeta {
	prompt: string;
	agentType: string;
	description?: string;
	maxTurns?: number;
	locks?: string[];
	contract: Contract;
	continuations: number;
}

const dispatchMeta = new Map<string, DispatchMeta>();

function decideContinuation(
	status: string,
	toolUses: number | undefined,
	result: string | undefined,
	meta: DispatchMeta | undefined,
): boolean {
	if (status !== "aborted") return false; // error/stopped: real failure or user stop
	if (!toolUses || toolUses <= 0) return false; // made no progress
	if (!result || !result.trim()) return false; // nothing to continue from
	if (!meta) return false; // not dispatched via our dispatch tool
	if (meta.continuations >= MAX_CONTINUATIONS) return false; // budget of continuations spent
	return true;
}

function buildContinuePrompt(
	meta: DispatchMeta,
	id: string,
	toolUses: number | undefined,
	result: string | undefined,
): string {
	const partial = (result ?? "").trim().slice(-4000);
	return [
		`CONTINUATION of a task interrupted by the turn limit (previous agent ${id}, ${toolUses ?? 0} tool uses).`,
		"",
		"Original task:",
		meta.prompt,
		"",
		"Partial output from the previous run (tail, last 4000 chars — read it before doing anything):",
		"<partial-output>",
		partial || "(empty)",
		"</partial-output>",
		"",
		"Contract: " +
			`creates=${JSON.stringify(meta.contract.creates ?? [])} ` +
			`modifies=${JSON.stringify(meta.contract.modifies ?? [])} ` +
			`locks=${JSON.stringify(meta.contract.locks ?? [])} ` +
			`excludes=${JSON.stringify(meta.contract.excludes ?? [])} ` +
			`deliverables=${JSON.stringify(meta.contract.deliverables ?? [])}`,
		"",
		"CONTINUE the task from where it stopped — do not redo completed work, do not re-read " +
			"files you already processed unless needed. Complete the deliverables and end with the " +
			'result. If you cannot finish either, end with FAILED <error-code> and a precise "remains" list.',
	].join("\n");
}

// Move locks held by `from` to `to` (single-writer preserved across the
// transfer — the locks never become unowned).
function transferLocks(from: string, to: string): void {
	for (const [lock, holder] of heldLocks) {
		if (holder === from) heldLocks.set(lock, to);
	}
}

function signalRpcReady() {
	rpcReady = true;
	for (const resolve of readyResolvers) resolve();
	readyResolvers = [];
}

function waitForRpcReady(timeoutMs: number): Promise<boolean> {
	if (rpcReady) return Promise.resolve(true);
	return new Promise((resolve) => {
		const onReady = () => resolve(true);
		readyResolvers.push(onReady);
		setTimeout(() => {
			const idx = readyResolvers.indexOf(onReady);
			if (idx >= 0) readyResolvers.splice(idx, 1);
			resolve(rpcReady);
		}, timeoutMs);
	});
}

/** Generic RPC call with a per-request reply envelope. */
function rpcCall(
	pi: ExtensionAPI,
	channel: string,
	params: Record<string, unknown>,
): Promise<{ success: boolean; data?: unknown; error?: string }> {
	return new Promise((resolve, reject) => {
		const requestId = randomUUID();
		const unsub = pi.events.on(`${channel}:reply:${requestId}`, (raw: unknown) => {
			unsub();
			resolve(raw as { success: boolean; data?: unknown; error?: string });
		});
		pi.events.emit(channel, { requestId, ...params });
		setTimeout(() => {
			unsub();
			reject(new Error(`${channel} timed out (no reply from pi-subagents)`));
		}, RPC_REPLY_TIMEOUT_MS);
	});
}

/** RPC spawn with a reply envelope. */
async function rpcSpawn(
	pi: ExtensionAPI,
	type: string,
	prompt: string,
	options: Record<string, unknown>,
): Promise<{ id: string }> {
	const reply = await rpcCall(pi, "subagents:rpc:spawn", { type, prompt, options });
	if (reply.success && reply.data) return reply.data as { id: string };
	throw new Error(reply.error ?? "spawn failed");
}

/**
 * Fail fast on a breaking RPC protocol change instead of a 15s spawn timeout.
 * Returns the version, or throws if the ping itself is unreachable — in which
 * case the caller proceeds (a broken spawn envelope surfaces later, loudly).
 */
async function pingProtocol(pi: ExtensionAPI): Promise<number> {
	const reply = await rpcCall(pi, "subagents:rpc:ping", {});
	if (reply.success && reply.data) {
		const version = (reply.data as { version?: number }).version;
		if (typeof version === "number") return version;
	}
	throw new Error("pi-subagents RPC ping returned no protocol version");
}

interface TerminalEvent {
	id: string;
	type: string;
	description: string;
	result?: string;
	error?: string;
	status: string;
	toolUses?: number;
	durationMs?: number;
	tokens?: { input: number; output: number; total: number };
}

/**
 * Wait for the terminal event (completed | failed) of a specific agent id.
 * The agent is registered in `pendingForeground` before any settle event can
 * be observed, so the module failure listener can always tell "owned by a
 * foreground wait" from "orphaned background agent". `dispose()` relinquishes
 * ownership (used on user abort) without resolving the event promise — the
 * agent keeps running and a later failure must notify.
 */
function waitForTerminal(
	pi: ExtensionAPI,
	agentId: string,
	timeoutMs: number,
): { promise: Promise<TerminalEvent>; dispose: () => void } {
	let timer: NodeJS.Timeout | undefined;
	let done = false;
	const unsubs: Array<() => void> = [];
	let resolveEvent: (e: TerminalEvent) => void = () => {};
	const promise = new Promise<TerminalEvent>((resolve) => {
		resolveEvent = resolve;
	});

	const cleanup = () => {
		if (timer) {
			clearTimeout(timer);
			activeWaitTimers.delete(timer);
			timer = undefined;
		}
		for (const unsub of unsubs) {
			try {
				unsub();
			} catch {
				/* ignore */
			}
		}
		pendingForeground.delete(agentId);
	};
	const finish = (event: TerminalEvent) => {
		if (done) return;
		done = true;
		cleanup();
		resolveEvent(event);
	};
	const onCompleted = (raw: unknown) => {
		const e = raw as TerminalEvent;
		if (e.id === agentId) finish(e);
	};
	const onFailed = (raw: unknown) => {
		const e = raw as TerminalEvent;
		if (e.id !== agentId) return;
		// Claim BEFORE finish() so the module failure listener — whatever its
		// invocation order relative to ours — sees the claim and skips its
		// notification. Ordering-independent dedup.
		failureClaims.add(agentId);
		finish(e);
	};

	unsubs.push(pi.events.on("subagents:completed", onCompleted));
	unsubs.push(pi.events.on("subagents:failed", onFailed));
	pendingForeground.add(agentId);
	timer = setTimeout(() => finish({ id: agentId, type: "", description: "", status: "wait-timeout" }), timeoutMs);
	activeWaitTimers.add(timer);

	const dispose = () => {
		if (done) return;
		done = true;
		cleanup();
	};
	return { promise, dispose };
}

// --- Lock registry (single-writer enforcement) ------------------------------

function claimLocks(locks: string[] | undefined, holder: string): void {
	if (!locks || locks.length === 0) return;
	for (const lock of locks) {
		const current = heldLocks.get(lock);
		if (current !== undefined && current !== holder) {
			const who = current.startsWith("pending-")
				? "a concurrent dispatch (still spawning)"
				: `agent ${current}`;
			throw new Error(
				`Lock "${lock}" is held by ${who} — refusing to dispatch (single-writer). ` +
					"Wait for it to settle or drop the lock from the contract.",
			);
		}
	}
	for (const lock of locks) heldLocks.set(lock, holder);
}

function releaseLocksFor(holder: string): void {
	for (const [lock, current] of heldLocks) {
		if (current === holder) heldLocks.delete(lock);
	}
}

// --- Deliverables verification ----------------------------------------------

function verifyDeliverables(
	cwd: string,
	contract: Contract,
): { missing: string[]; present: string[]; empty: string[] } {
	const missing: string[] = [];
	const present: string[] = [];
	const empty: string[] = [];
	// A deliverable whose first token looks like a path (contains a separator
	// or ends with a file extension) is checked for existence too; free-text
	// deliverables ("test passes") can't be file-verified.
	const pathLike = (s: string) => /[/\\]/.test(s) || /\.[A-Za-z0-9]{1,5}$/.test(s);
	const check = (rel: string) => {
		if (!rel) return;
		const abs = path.resolve(cwd, rel);
		if (!fs.existsSync(abs)) {
			missing.push(rel);
			return;
		}
		present.push(rel);
		// A contract file that landed empty is a red flag, not a deliverable.
		try {
			if (fs.statSync(abs).size === 0) empty.push(rel);
		} catch {
			/* race with cleanup */
		}
	};
	for (const rel of contract.creates ?? []) check(rel);
	for (const rel of contract.modifies ?? []) check(rel);
	for (const d of contract.deliverables ?? []) {
		const first = d.trim().split(/\s+/)[0];
		if (first && pathLike(first)) check(first);
	}
	return { missing, present, empty };
}

function formatTokens(n: number): string {
	if (n < 1000) return String(n);
	if (n < 10000) return `${(n / 1000).toFixed(1)}k`;
	return `${Math.round(n / 1000)}k`;
}

// --- LSP diagnostics tool helpers ----------------------------------------
// clangd batch diagnostics (`clangd --check`) with the repo's compile
// databases: build/gcc-debug for the firmware image, build/host-tests for
// host test sources. Python goes through the project's ruff.

const CLANGD_DIAG_RE = /^([EW])\[[^\]]+\]\s+(?:\[([^\]]+)\] )?(?:Line (\d+)(?::(\d+))?): (.*)$/;

interface ClangdDiag {
	severity: "E" | "W";
	code: string;
	line: number;
	col?: number;
	message: string;
}

function runCli(
	cmd: string,
	args: string[],
	opts: { cwd: string; timeoutMs: number },
): Promise<{ code: number; stdout: string; stderr: string }> {
	return new Promise((resolve, reject) => {
		execFile(
			cmd,
			args,
			{ cwd: opts.cwd, timeout: opts.timeoutMs, maxBuffer: 16 * 1024 * 1024, windowsHide: true },
			(err, stdout, stderr) => {
				if (err && (err as { killed?: boolean }).killed) {
					reject(new Error(`${cmd} timed out after ${opts.timeoutMs}ms`));
					return;
				}
				const ec = (err as { code?: unknown } | null)?.code;
				resolve({
					code: typeof ec === "number" ? ec : err ? 1 : 0,
					stdout: stdout ?? "",
					stderr: stderr ?? "",
				});
			},
		);
	});
}

function parseClangdDiags(output: string): ClangdDiag[] {
	const diags: ClangdDiag[] = [];
	for (const raw of output.split("\n")) {
		if (raw.startsWith("I[")) continue; // clangd info logs
		const m = raw.match(CLANGD_DIAG_RE);
		if (!m) continue; // internal logs (e.g. IncludeCleaner) carry no Line N
		diags.push({
			severity: m[1] as "E" | "W",
			code: m[2] ?? "",
			line: Number(m[3]),
			col: m[4] ? Number(m[4]) : undefined,
			message: m[5],
		});
	}
	return diags;
}

function fileInCompileDb(dbPath: string, absFile: string): boolean {
	try {
		const escaped = absFile.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
		return new RegExp(`"file"\\s*:\\s*"${escaped}"`).test(fs.readFileSync(dbPath, "utf8"));
	} catch {
		return false;
	}
}

// Run clangd --check on one repo-relative C/C++ file against the right
// compile DB (firmware vs host tests). Shared by the `lsp` tool and the
// auto-diagnostics watcher.
type DiagResult = { diags: ClangdDiag[]; db: string } | { error: string };

async function clangdDiagnostics(repo: string, rel: string): Promise<DiagResult> {
	const hostTree = rel.startsWith("tests/") || rel.startsWith("desktop/");
	const dbRel = hostTree
		? "build/host-tests/compile_commands.json"
		: "build/gcc-debug/compile_commands.json";
	const dbPath = path.join(repo, dbRel);
	if (!fs.existsSync(dbPath)) {
		return {
			error: `${dbRel} missing — run ${hostTree ? "'make test-c'" : "'make build'"} once, then retry`,
		};
	}
	const abs = path.resolve(repo, rel);
	if (!fileInCompileDb(dbPath, abs)) {
		return {
			error: `${rel} has no entry in ${dbRel} (not compiled into that build). ` +
				(hostTree
					? "The host-test DB only covers tests/ sources."
					: "The firmware DB only covers the firmware image (src/, ports/, platform/)."),
		};
	}
	const dbDir = path.join(repo, dbRel.replace("/compile_commands.json", ""));
	const r = await runCli(
		"clangd",
		[
			`--check=${abs}`,
			`--compile-commands-dir=${dbDir}`,
			"--enable-config", // pick up .clangd (newlib isystem for arm-none-eabi)
		],
		{ cwd: repo, timeoutMs: 180000 },
	);
	return { diags: parseClangdDiags(`${r.stdout}\n${r.stderr}`), db: dbRel };
}

function formatUsage(tokens?: TerminalEvent["tokens"]): Record<string, unknown> | undefined {
	if (!tokens) return undefined;
	// Real package shape is {input, output, total} — never fabricate cache/cost.
	return { input: tokens.input, output: tokens.output, total: tokens.total };
}

function failureReport(e: TerminalEvent): string {
	const parts = [`Subagent FAILED (${e.status})`, `agent: ${e.type}`, `id: ${e.id}`];
	if (e.description) parts.push(`description: ${e.description}`);
	if (e.error) parts.push(`error: ${e.error}`);
	const result = e.result?.trim();
	if (result) parts.push(`agent output:\n${result.slice(-2000)}`);
	return parts.join("\n");
}

// --- Transcript path (mirrors package output-file.ts createOutputFilePath) ---

function encodeCwd(cwd: string): string {
	return cwd.replace(/[/\\]/g, "-").replace(/^[A-Za-z]:-/, "").replace(/^-+/, "");
}

function transcriptPath(
	cwd: string,
	agentId: string,
	ctx: { sessionManager?: { getSessionId?: () => string } },
): string | undefined {
	const sessionId = ctx.sessionManager?.getSessionId?.();
	if (!sessionId) return undefined;
	const root = path.join(os.tmpdir(), `pi-subagents-${process.getuid?.() ?? 0}`);
	return path.join(root, encodeCwd(cwd), sessionId, "tasks", `${agentId}.output`);
}

// Test-only escape hatch: exports the pure logic for direct import (Node type
// stripping) without going through the pi extension API. Inert when pi loads
// the extension — only the default export is consumed.
export const __test = {
	claimLocks,
	releaseLocksFor,
	transferLocks,
	verifyDeliverables,
	formatUsage,
	encodeCwd,
	transcriptPath,
	buildDispatchPrompt,
	buildContinuePrompt,
	decideContinuation,
	applyTemplate,
	DISPATCH_TEMPLATES,
	loadProjectAgents,
	ERROR_STATUSES,
	SUCCESS_STATUSES,
	parseClangdDiags,
	fileInCompileDb,
	clangdDiagnostics,
	CLANGD_DIAG_RE,
	MAX_CONTINUATIONS,
};

export default function (pi: ExtensionAPI) {
	// --- RPC readiness ------------------------------------------------
	unsubscribers.push(pi.events.on("subagents:ready", () => signalRpcReady()));

	// Auto-LSP watcher: re-anchor to the session cwd. The extension module is
	// re-evaluated per session (old instance gets session_shutdown), so this
	// fires exactly once per instance and needs no explicit unsubscribe.
	pi.on("session_start", (_ev, ctx) => setupCWatchers(ctx.cwd));

	// --- Lock release on settle (locks stay held until the agent actually
	// finishes — including agents whose wait was aborted/timed out). Failed
	// agents release in the failure handler below — except turn-limited ones
	// with progress, whose locks transfer to an auto-spawned continuation.
	unsubscribers.push(
		pi.events.on("subagents:completed", (raw) => {
			const id = (raw as TerminalEvent).id;
			releaseLocksFor(id);
			dispatchMeta.delete(id); // meta is only needed until settle
		}),
	);

	// --- Failure listener: never silent; turn-limited agents continue ----
	unsubscribers.push(
		pi.events.on("subagents:failed", async (raw: unknown) => {
			const e = raw as TerminalEvent;
			// Owned by an in-flight foreground wait: it reports inline. If that
			// wait was aborted/timed out, ownership was relinquished (the entry
			// is gone), so this failure must notify instead.
			if (pendingForeground.has(e.id)) return;
			// Already claimed (foreground onFailed, or a duplicate emit).
			if (failureClaims.has(e.id)) return;
			failureClaims.add(e.id);

			// Turn-limited with progress → auto-continue in background instead
			// of failing. Locks transfer to the continuation; the failure path
			// below only runs when there is nothing to continue.
			const meta = dispatchMeta.get(e.id);
			if (decideContinuation(e.status, e.toolUses, e.result, meta) && meta) {
				const nextTurns = Math.min((meta.maxTurns ?? 30) * Math.pow(2, meta.continuations + 1), 240);
				meta.continuations += 1;
				try {
					// Spawn BEFORE releasing e.id's locks — single-writer stays
					// held across the hand-off, so no concurrent dispatch can
					// claim the resource mid-transition.
					const reply = await rpcSpawn(
						pi,
						meta.agentType,
						buildContinuePrompt(meta, e.id, e.toolUses, e.result),
						{
							description: `cont#${meta.continuations}: ${meta.description ?? meta.agentType}`,
							isBackground: true,
							maxTurns: nextTurns,
						},
					);
					transferLocks(e.id, reply.id);
					dispatchMeta.delete(e.id); // copied into the continuation entry below
					dispatchMeta.set(reply.id, { ...meta });
					pi.sendMessage(
						{
							customType: "task-continued",
							content:
								`Agent ${e.id} (${e.type}) hit its turn budget after ${e.toolUses} tool uses ` +
								`with partial output — auto-continued in background as ${reply.id} ` +
								`(cont ${meta.continuations}/${MAX_CONTINUATIONS}, maxTurns ${nextTurns}). Locks transferred.`,
							display: true,
							details: {
								parent: e.id,
								child: reply.id,
								continuation: meta.continuations,
								maxTurns: nextTurns,
							},
						},
						{ deliverAs: "followUp", triggerTurn: false },
					);
					return; // locks now belong to the continuation
				} catch {
					// Continuation spawn failed — fall through to the failure report.
				}
			}
			releaseLocksFor(e.id);
			dispatchMeta.delete(e.id);
			// Structured message the orchestrator LLM can parse and act on.
			// (Renders visibly in the transcript via the task-failure renderer;
			// pi.events handlers have no ctx, so the rendered message IS the notification.)
			pi.sendMessage(
				{
					customType: "task-failure",
					content:
						`<task-failure>\n<id>${e.id}</id>\n<agent>${e.type}</agent>\n` +
						`<description>${e.description ?? ""}</description>\n<status>${e.status}</status>\n` +
						`<error>${e.error ?? ""}</error>\n<result>\n${(e.result ?? "").slice(-2000)}\n</result>\n</task-failure>`,
					display: true,
					// details also carries the (truncated) result — never the
					// full untruncated output, to keep session history lean.
					details: {
						id: e.id,
						type: e.type,
						status: e.status,
						error: e.error,
						result: (e.result ?? "").slice(-4000),
					},
				},
				{ deliverAs: "followUp", triggerTurn: true },
			);
		}),
	);

	// --- dispatch tool --------------------------------------------------
	pi.registerTool({
		name: "dispatch",
		label: "Dispatch",
		description: [
			"Dispatch a task to a project subagent with a structured contract and hard-fail reporting.",
			"Agents: scout, planner, worker, reviewer, ghidra-evidence, ble-migration, verification-hil, app-runtime.",
			"Locks are enforced single-writer: a conflicting concurrent dispatch is refused while a lock is held.",
			"The pi-subagents RPC protocol version is verified before spawn.",
			"Foreground (default) waits up to wait_timeout_s and returns the agent's final output; a failure returns an explicit FAILED report with status, error, and deliverables check. ",
			"Background (run_in_background: true) returns the agent id immediately; completion/failure notifications arrive in the conversation, and get_subagent_result polls/waits on the id.",
		].join(" "),
		promptSnippet: "Dispatch a task to a project subagent with a structured contract (creates/modifies/locks/excludes/deliverables)",
		promptGuidelines: [
			"Use dispatch for all subagent work. Always fill the contract fields — creates, modifies, locks, excludes, deliverables — so the agent has boundaries. ",
			"Use dispatch with run_in_background: true for parallel independent tasks; collect with get_subagent_result(wait: true) or read the completion notification. ",
			"Treat any result containing FAILED as a failure: read the report, then retry, re-plan, or stop — never move on silently.",
		],
		parameters: Type.Object({
			task: Type.String({ description: "The task for the agent" }),
			agent: Type.String({
				description:
					"Agent type: scout, planner, worker, reviewer, ghidra-evidence, ble-migration, verification-hil, app-runtime",
			}),
			description: Type.Optional(Type.String({ description: "Short 3-5 word summary shown in the UI" })),
			run_in_background: Type.Optional(
				Type.Boolean({ description: "Return immediately and notify on completion. Default: false", default: false }),
			),
			creates: Type.Optional(Type.Array(Type.String({ description: "Exact files (paths) the agent may create" }))),
			modifies: Type.Optional(Type.Array(Type.String({ description: "Exact files (paths) the agent may modify" }))),
			locks: Type.Optional(
				Type.Array(
					Type.String({
						description:
							"Single-writer resources held and ENFORCED — a conflicting concurrent dispatch is refused while held, e.g. ghidra:ap510l_cm4, jlink:AP510DLA-CBR, display_service tap",
					}),
				),
			),
			excludes: Type.Optional(Type.Array(Type.String({ description: "Scope boundaries — what the agent must NOT touch" }))),
			deliverables: Type.Optional(Type.Array(Type.String({ description: "Measurable outputs to verify on completion" }))),
			max_turns: Type.Optional(Type.Number({ description: "Cap on agent turns (overrides agent default)" })),
			template: Type.Optional(
				Type.String({
					description:
						"Canned workflow preamble: docs | evidence | code | audit | review. Prepends task-shape rules (no code change, cite evidence, run lsp+tests, etc.) to the task.",
				}),
			),
			wait_timeout_s: Type.Optional(
				Type.Number({ description: `Foreground wait cap in seconds (default ${DEFAULT_WAIT_TIMEOUT_S})` }),
			),
		}),

		async execute(_toolCallId, params, signal, onUpdate, ctx) {
			const agents = loadProjectAgents(ctx.cwd);
			const agent = agents.find((a) => a.name === params.agent);
			if (!agent) {
				const available = agents.map((a) => `${a.name} (${a.description})`).join("; ") || "none";
				throw new Error(
					`Unknown agent "${params.agent}". Available project agents: ${available}. ` +
						"Refusing to fall back — no silent substitution.",
				);
			}

			if (!(await waitForRpcReady(RPC_READY_TIMEOUT_MS))) {
				throw new Error(
					"pi-subagents is not ready (no subagents:ready within " +
						`${RPC_READY_TIMEOUT_MS}ms). Is @tintinweb/pi-subagents installed?`,
				);
			}

			// Fail fast on a breaking RPC protocol change instead of a spawn
			// timeout; if the ping itself is unreachable, proceed and let the
			// spawn reply timeout surface real breakage.
			let protocolVersion: number | undefined;
			try {
				protocolVersion = await pingProtocol(pi);
			} catch {
				protocolVersion = undefined;
			}
			if (protocolVersion !== undefined && protocolVersion !== EXPECTED_PROTOCOL_VERSION) {
				throw new Error(
					`pi-subagents RPC protocol mismatch: expected v${EXPECTED_PROTOCOL_VERSION}, got v${protocolVersion}. ` +
						"Update orchestrator.ts for the new subagents API.",
				);
			}

			const contract: Contract = {
				creates: params.creates,
				modifies: params.modifies,
				locks: params.locks,
				excludes: params.excludes,
				deliverables: params.deliverables,
			};
			const prompt = buildDispatchPrompt(applyTemplate(params.task, params.template), contract);
			const isBackground = params.run_in_background ?? false;
			const waitTimeoutMs = (params.wait_timeout_s ?? DEFAULT_WAIT_TIMEOUT_S) * 1000;

			// Claim single-writer locks BEFORE spawn (with a provisional holder)
			// so a lock conflict refuses the dispatch cleanly and never orphans
			// an already-spawned agent.
			const lockToken = `pending-${randomUUID()}`;
			claimLocks(params.locks, lockToken);

			let id: string;
			try {
				const reply = await rpcSpawn(pi, params.agent, prompt, {
					description: params.description ?? params.task.slice(0, 60),
					isBackground,
					...(params.max_turns ? { maxTurns: params.max_turns } : {}),
				});
				id = reply.id;
				// Rebind the provisional lock claim to the real agent id.
				for (const lock of params.locks ?? []) {
					if (heldLocks.get(lock) === lockToken) heldLocks.set(lock, id);
				}
				// Remember the dispatch so a turn-limited background agent can be
				// auto-continued (same contract, doubled cap) instead of failing.
				dispatchMeta.set(id, {
					prompt,
					agentType: params.agent,
					description: params.description,
					maxTurns: params.max_turns ?? agent.maxTurns, // effective cap: dispatch override or agent-file pin
					locks: params.locks,
					contract,
					continuations: 0,
				});
			} catch (err) {
				releaseLocksFor(lockToken);
				throw new Error(`dispatch spawn failed: ${err instanceof Error ? err.message : String(err)}`);
			}

			const transcript = transcriptPath(ctx.cwd, id, ctx as { sessionManager?: { getSessionId?: () => string } });
			const makeDetails = (extra: Record<string, unknown>) => ({
				id,
				agent: params.agent,
				background: isBackground,
				contract,
				...(protocolVersion !== undefined ? { protocol: protocolVersion } : {}),
				...(transcript ? { transcript } : {}),
				...extra,
			});

			if (isBackground) {
				const locksNote =
					(params.locks?.length ?? 0) > 0 ? ` Locks held: ${(params.locks ?? []).join(", ")}.` : "";
				return {
					content: [
						{
							type: "text",
							text:
								`Dispatched ${params.agent} in background (id: ${id}).` +
								`${locksNote}` +
								` You will receive a completion/failure notification when it settles. ` +
								`You can also poll with get_subagent_result({ agent_id: "${id}" }) or steer it with steer_subagent.`,
						},
					],
					details: makeDetails({ status: "running" }),
				};
			}

			// Foreground: wait for the terminal event.
			const wait = waitForTerminal(pi, id, waitTimeoutMs);
			const startedAt = Date.now();
			const event = await new Promise<TerminalEvent>((resolve) => {
				let settled = false;
				const finish = (e: TerminalEvent) => {
					if (settled) return;
					settled = true;
					resolve(e);
				};
				const abortHandler = () => {
					// Relinquish ownership immediately: the agent continues in
					// background, and a later failure must surface as a
					// task-failure notification rather than being suppressed.
					wait.dispose();
					finish({ id, type: params.agent, description: params.description ?? "", status: "aborted" });
				};
				if (signal) {
					if (signal.aborted) abortHandler();
					else signal.addEventListener("abort", abortHandler, { once: true });
				}
				wait.promise.then((e) => finish(e));
				// Progress updates while waiting.
				const progress = setInterval(() => {
					if (settled) {
						clearInterval(progress);
						return;
					}
					const elapsed = Math.round((Date.now() - startedAt) / 1000);
					onUpdate?.({
						content: [{ type: "text", text: `Waiting for ${params.agent}… ${elapsed}s` }],
						details: makeDetails({ status: "running", elapsedSec: elapsed }),
					});
				}, 5000);
			});

			const elapsed = Math.round((Date.now() - startedAt) / 1000);
			const isErrorStatus = ERROR_STATUSES.has(event.status) || !SUCCESS_STATUSES.has(event.status);
			const { missing, present, empty } = verifyDeliverables(ctx.cwd, contract);

			if (event.status === "wait-timeout") {
				return {
					content: [
						{
							type: "text",
							text:
								`Dispatch wait timed out after ${Math.round(waitTimeoutMs / 1000)}s — ` +
								`${params.agent} CONTINUED in background (id: ${id}). ` +
								`Poll with get_subagent_result({ agent_id: "${id}" }) for the result; ` +
								`a failure will surface as a task-failure notification.`,
						},
					],
					details: makeDetails({ status: "continued-background", elapsedSec: elapsed }),
				};
			}
			if (event.status === "aborted") {
				return {
					content: [
						{
							type: "text",
							text:
								`Dispatch wait aborted by user — ${params.agent} CONTINUED in background (id: ${id}). ` +
								`Poll with get_subagent_result({ agent_id: "${id}" }) for the result; ` +
								`a failure will surface as a task-failure notification.`,
						},
					],
					details: makeDetails({ status: "continued-background", elapsedSec: elapsed }),
				};
			}

			const usage = formatUsage(event.tokens);
			if (isErrorStatus) {
				const report = failureReport(event);
				return {
					content: [{ type: "text", text: report }],
					details: makeDetails({
						status: "failed",
						agentStatus: event.status,
						error: event.error,
						elapsedSec: elapsed,
						toolUses: event.toolUses,
						usage,
						deliverables: { present, missing, empty },
					}),
				};
			}

			const finalOutput = (event.result ?? "").trim();
			const issues: string[] = [];
			if (missing.length > 0) {
				issues.push(
					`Contract files not found on disk: ${missing.join(", ")}` +
						(present.length > 0 ? ` (found: ${present.join(", ")})` : ""),
				);
			}
			if (empty.length > 0) issues.push(`Contract files are empty (0 bytes): ${empty.join(", ")}`);
			const missingNote = issues.length > 0 ? `\n\n⚠ ${issues.join("; ")}` : "";
			return {
				content: [{ type: "text", text: `${finalOutput || "(no output)"}${missingNote}` }],
				details: makeDetails({
					status: "completed",
					elapsedSec: elapsed,
					toolUses: event.toolUses,
					usage,
					deliverables: { present, missing, empty },
				}),
			};
		},

		renderCall(args, theme) {
			const agent = (args.agent as string) ?? "...";
			const task = ((args.task as string) ?? "").slice(0, 70);
			const bg = args.run_in_background ? " · bg" : "";
			return new Text(
				theme.fg("toolTitle", theme.bold("dispatch ")) +
					theme.fg("accent", agent) +
					theme.fg("muted", `${bg} · `) +
					theme.fg("dim", task),
				0,
				0,
			);
		},

		renderResult(result, { expanded }, theme) {
			const details = result.details as Record<string, any> | undefined;
			const text = result.content[0]?.type === "text" ? result.content[0].text : "(no output)";
			if (!details) return new Text(text, 0, 0);

			const status = details.status as string;
			const isError = status === "failed";
			const icon = isError ? theme.fg("error", "✗") : theme.fg("success", "✓");
			const header = `${icon} ${theme.fg("toolTitle", theme.bold("dispatch "))}${theme.fg("accent", details.agent ?? "")} — ${status}`;
			let body = header;
			if (!expanded) {
				const lines = text.split("\n");
				body += `\n${theme.fg("dim", lines.slice(0, 8).join("\n"))}`;
				if (lines.length > 8) body += `\n${theme.fg("muted", "(Ctrl+O to expand)")}`;
			} else {
				body += `\n${theme.fg("toolOutput", text)}`;
			}
			const meta: string[] = [];
			if (details.elapsedSec) meta.push(`${details.elapsedSec}s`);
			if (details.toolUses) meta.push(`${details.toolUses} tool uses`);
			if (details.usage?.input) meta.push(`↑${formatTokens(details.usage.input)}`);
			if (details.usage?.output) meta.push(`↓${formatTokens(details.usage.output)}`);
			const missing = details.deliverables?.missing;
			if (missing?.length) meta.push(`${theme.fg("warning", `missing: ${missing.join(", ")}`)}`);
			const empty = details.deliverables?.empty;
			if (empty?.length) meta.push(`${theme.fg("warning", `empty: ${empty.join(", ")}`)}`);
			if (meta.length) body += `\n${theme.fg("dim", meta.join(" · "))}`;
			return new Text(body, 0, 0);
		},
	});

	// --- lsp diagnostics tool ---------------------------------------------
	pi.registerTool({
		name: "lsp",
		label: "LSP diagnostics",
		description: [
			"Run language-server diagnostics on one file: clangd for C/C++, ruff for Python.",
			"Firmware sources (src/, ports/) resolve against build/gcc-debug (cross compile DB); host tests (tests/*.c) against build/host-tests; Python against the project's ruff.",
			"Requires the relevant build to have run first (make build for firmware, make test-c for host tests).",
			"Diagnostics are advisory: make build / make test are the ground truth for firmware and host tests respectively.",
			"Set fix:true to auto-format the file (clang-format -i for C/C++, ruff check --fix + ruff format for Python) — the same tools the make format target uses.",
		].join(" "),
		promptSnippet: "Run LSP diagnostics on a file (clangd for C/C++, ruff for Python)",
		promptGuidelines: [
			"Run lsp on a source file after editing it to catch type/static errors before a full build.",
			"Pass fix:true to auto-format a file you edited, keeping make format-check green.",
			"Host test files (tests/*.c) need build/host-tests/compile_commands.json — run make test-c once if the tool reports no compile command.",
		],
		parameters: Type.Object({
			file: Type.String({
				description:
					"Repo-relative path to the file to diagnose (e.g. src/ble_peripheral.c, tests/test_player_state.c, tools/arachnid.py)",
			}),
			fix: Type.Optional(
				Type.Boolean({ description: "Also auto-format the file. Default: false" }),
			),
		}),

		async execute(_toolCallId, params, _signal, _onUpdate, ctx) {
			const repo = ctx.cwd;
			const rel = params.file;
			const abs = path.resolve(repo, rel);
			if (abs !== repo && !abs.startsWith(repo + path.sep)) {
				throw new Error(`refusing to diagnose ${rel}: resolves outside the repo`);
			}
			if (!fs.existsSync(abs)) throw new Error(`file not found: ${rel}`);
			const isPy = rel.endsWith(".py");
			const isC = /\.(c|h)$/.test(rel);
			if (!isPy && !isC) {
				throw new Error(`unsupported file type: ${rel} (expect .c/.h/.py)`);
			}
			const fix = params.fix ?? false;
			const lines: string[] = [];

			if (isPy) {
				const ruff = path.join(repo, ".venv/bin/ruff");
				if (fix) {
					await runCli(ruff, ["check", "--fix", abs], { cwd: repo, timeoutMs: 60000 });
					await runCli(ruff, ["format", abs], { cwd: repo, timeoutMs: 60000 });
				}
				const r = await runCli(ruff, ["check", "--output-format=concise", abs], {
					cwd: repo,
					timeoutMs: 60000,
				});
				const out = `${r.stdout}\n${r.stderr}`.trim();
				const diags = out ? out.split("\n").filter((l) => l.includes(":")) : [];
				lines.push(`ruff: ${diags.length === 0 ? "clean" : `${diags.length} diagnostic(s)`}`);
				if (diags.length > 0) lines.push("", ...diags);
				return {
					content: [{ type: "text", text: lines.join("\n") }],
					details: { engine: "ruff", count: diags.length, fixed: fix },
				};
			}

			// C/C++: pick the compile DB by source tree (shared helper).
			// Format FIRST so the reported diagnostics describe the final file
			// (the Python path above already fixes before checking).
			if (fix) {
				await runCli(path.join(repo, ".venv/bin/clang-format"), ["-i", abs], {
					cwd: repo,
					timeoutMs: 60000,
				});
			}
			const res = await clangdDiagnostics(repo, rel);
			if ("error" in res) throw new Error(res.error);
			const diags = res.diags;
			const errs = diags.filter((d) => d.severity === "E");
			const warns = diags.filter((d) => d.severity === "W");
			lines.push(
				`clangd (${res.db.replace("/compile_commands.json", "")}): ${
					diags.length === 0
						? "clean"
						: `${errs.length} error(s), ${warns.length} warning(s)`
				}`,
			);
			for (const d of diags) {
				const loc = d.col !== undefined ? `${d.line}:${d.col}` : String(d.line);
				lines.push(
					`${d.severity === "E" ? "error" : "warning"} ${d.code ? `[${d.code}] ` : ""}${loc}: ${d.message}`,
				);
			}
			return {
				content: [{ type: "text", text: lines.join("\n") }],
				details: { engine: "clangd", db: res.db, errors: errs.length, warnings: warns.length, fixed: fix },
			};
		},

		renderCall(args, theme) {
			const file = (args.file as string) ?? "...";
			const fixNote = args.fix ? " · fix" : "";
			return new Text(
				theme.fg("toolTitle", theme.bold("lsp ")) +
					theme.fg("accent", file) +
					theme.fg("muted", fixNote),
				0,
				0,
			);
		},
	});

	// --- auto-LSP on C edits ---------------------------------------------
	// Watches the repo's C source trees; any .c/.h write (from any tool or
	// agent — file-system level) triggers clangd diagnostics on the changed
	// file. Non-empty results are surfaced in-session as a compact, non-
	// interrupting follow-up; clean edits stay silent. The `lsp` tool gives
	// the same diagnostics on demand with optional auto-format.
	const C_TREES = ["src", "tests", "ports", "platform"];
	let repo = ""; // set on session_start; used by the watcher + diagnostics
	const pendingDiags = new Map<string, number>();
	let diagTimer: NodeJS.Timeout | undefined;
	let cWatchers: fs.FSWatcher[] = [];

	function scheduleDiagnostics(rel: string) {
		pendingDiags.set(rel, Date.now());
		if (diagTimer) clearTimeout(diagTimer);
		diagTimer = setTimeout(async () => {
			diagTimer = undefined;
			const files = [...pendingDiags.keys()];
			pendingDiags.clear();
			if (files.length === 0) return;
			const cap = files.slice(0, 3); // bound clangd cost on burst rewrites
			const out: string[] = [];
			for (const f of cap) {
				const res = await clangdDiagnostics(repo, f);
				if ("error" in res) continue; // DB missing/not compiled — silent
				if (res.diags.length === 0) continue; // clean edit — silent
				const errs = res.diags.filter((d) => d.severity === "E").length;
				const warns = res.diags.length - errs;
				out.push(`${f}: ${errs} error(s), ${warns} warning(s)`);
				for (const d of res.diags.slice(0, 6)) {
					out.push(`  ${d.severity === "E" ? "E" : "W"} ${d.code} ${d.line}: ${d.message}`);
				}
			}
			if (out.length > 0) {
				pi.sendMessage(
					{
						customType: "lsp-diagnostics",
						content: `LSP diagnostics on recent C edit(s):\n${out.join("\n")}`,
						display: true,
						details: { files: cap, diagLines: out.length },
					},
					{ deliverAs: "followUp", triggerTurn: false },
				);
			}
		}, 900);
	}

	function setupCWatchers(cwd: string) {
		repo = cwd;
		for (const w of cWatchers) {
			try {
				w.close();
			} catch {
				/* ignore */
			}
		}
		cWatchers = [];
		pendingDiags.clear();
		for (const tree of C_TREES) {
			const dir = path.join(cwd, tree);
			if (!fs.existsSync(dir)) continue;
			try {
				const w = fs.watch(dir, { recursive: true }, (_ev, name) => {
					if (!name || !/\.(c|h)$/.test(name)) return;
					scheduleDiagnostics(path.join(tree, name));
				});
				w.on("error", () => {
					/* watcher dropped (e.g. dir removed) — re-established on next session */
				});
				cWatchers.push(w);
			} catch {
				/* recursive watch unsupported — skip tree silently */
			}
		}
	}

	pi.registerMessageRenderer("lsp-diagnostics", (message, { expanded }, theme) => {
		const text = typeof message.content === "string" ? message.content : "";
		const [head, ...rest] = text.split("\n");
		let body = `${theme.fg("warning", theme.bold("⚡ LSP"))} ${theme.fg("dim", head)}`;
		const shown = expanded ? rest : rest.slice(0, 8);
		if (shown.length > 0) body += `\n${theme.fg("toolOutput", shown.join("\n"))}`;
		if (!expanded && rest.length > 8) body += `\n${theme.fg("muted", "(Ctrl+O to expand)")}`;
		return new Text(body, 0, 0);
	});

	// --- custom compaction: cheap model + user instructions ---------------
	// Offload context compaction to the fast flash model instead of the main
	// orchestrator model, and thread any `/compact <instructions>` focus text
	// through to the summarizer. Falls back to pi's default compaction (main
	// model) if the fallback model is unavailable or summarization fails.
	const COMPACTION_MODEL = { provider: "opencode-go", modelId: "deepseek-v4-flash" };
	const COMPACTION_MAX_TOKENS = 8192;

	pi.on("session_before_compact", async (event, ctx) => {
		const { preparation, customInstructions, signal } = event;
		const { messagesToSummarize, turnPrefixMessages, tokensBefore, firstKeptEntryId, previousSummary, fileOps } =
			preparation;

		const model = ctx.modelRegistry.find(COMPACTION_MODEL.provider, COMPACTION_MODEL.modelId);
		if (!model) return; // not available → default compaction with the main model

		const allMessages = [...messagesToSummarize, ...turnPrefixMessages];
		if (allMessages.length === 0) return;

		// Mirror the default compaction's cumulative file tracking so nested
		// compactions keep the full read/modified history.
		const modified = new Set<string>([...fileOps.written, ...fileOps.edited]);
		const readFiles = [...fileOps.read].filter((f) => !modified.has(f));
		const modifiedFiles = [...modified];

		const conversationText = serializeConversation(convertToLlm(allMessages));
		const focus = customInstructions?.trim();
		const previousContext = previousSummary
			? `\n\n## Previous summary (iterative context)\n${previousSummary}`
			: "";
		const focusLine = focus
			? `\n\n## Compaction instructions\nThe user supplied these focus instructions — prioritize them when deciding what to keep:\n${focus}`
			: "";

		const summaryMessages = [
			{
				role: "user" as const,
				content: [
					{
						type: "text" as const,
						text: `You are a conversation summarizer for a coding session. Produce a structured summary that lets the work continue without losing context.${previousContext}${focusLine}

Use this exact markdown structure:

## Goal
[What the user is trying to accomplish]

## Constraints & Preferences
- [Requirements the user mentioned]

## Progress
### Done
- [x] [Completed tasks]
### In Progress
- [ ] [Current work]
### Blocked
- [Issues, if any]

## Key Decisions
- [Decision]: [Rationale]

## Next Steps
1. [What should happen next]

## Critical Context
- [Data needed to continue]

Be thorough but concise. Reference files and symbols, not bare line numbers (they drift). Preserve pending work, blockers, and uncommitted changes.${focus ? `\n\nFollow the user's compaction instructions above.` : ""}

<conversation>
${conversationText}
</conversation>`,
					},
				],
				timestamp: Date.now(),
			},
		];

		try {
			const response = await ctx.modelRegistry.complete(
				model,
				{ messages: summaryMessages },
				{ maxTokens: COMPACTION_MAX_TOKENS, signal, cacheRetention: "none", sessionId: randomUUID() },
			);
			const summary = response.content
				.filter((c): c is { type: "text"; text: string } => c.type === "text")
				.map((c) => c.text)
				.join("\n");
			if (!summary.trim()) return; // empty → default compaction
			return {
				compaction: {
					summary,
					firstKeptEntryId,
					tokensBefore,
					usage: response.usage,
					details: { readFiles, modifiedFiles },
				},
			};
		} catch {
			return; // any failure → default compaction
		}
	});

	// --- task-continued message renderer ---------------------------------
	pi.registerMessageRenderer("task-continued", (message, { expanded }, theme) => {
		const data = (message as any).details as Record<string, any> | undefined;
		let body = `${theme.fg("warning", theme.bold("↻ Agent continued"))}`;
		if (data?.child) body += ` ${theme.fg("accent", data.child)}`;
		if (data?.continuation) body += ` ${theme.fg("dim", `(cont ${data.continuation})`)}`;
		if (data?.parent) body += `\n${theme.fg("dim", `parent: ${data.parent}`)}`;
		const text = typeof message.content === "string" ? message.content : "";
		const tail = text.split("\n").slice(0, 6).join("\n");
		body += `\n${theme.fg("dim", expanded ? text : tail)}`;
		if (!expanded && text.split("\n").length > 6) body += `\n${theme.fg("muted", "(Ctrl+O to expand)")}`;
		return new Text(body, 0, 0);
	});

	// --- task-failure message renderer -----------------------------------
	pi.registerMessageRenderer("task-failure", (message, { expanded }, theme) => {
		const data = (message as any).details as Record<string, any> | undefined;
		let body = `${theme.fg("error", theme.bold("✗ Subagent failed"))}`;
		if (data?.description) body += ` ${theme.fg("accent", data.description)}`;
		if (data?.status) body += ` ${theme.fg("error", `[${data.status}]`)}`;
		if (data?.error) body += `\n${theme.fg("error", data.error)}`;
		const text = typeof message.content === "string" ? message.content : "";
		const resultMatch = text.match(/<result>([\s\S]*?)<\/result>/);
		if (resultMatch && resultMatch[1].trim()) {
			const tail = resultMatch[1].trim().slice(-1500);
			body += `\n${theme.fg("dim", expanded ? tail : tail.split("\n").slice(0, 10).join("\n"))}`;
		}
		if (!expanded) body += `\n${theme.fg("muted", "(Ctrl+O to expand full failure report)")}`;
		return new Text(body, 0, 0);
	});

	// Cleanup across session reloads.
	unsubscribers.push(() => {
		rpcReady = false;
		readyResolvers = [];
		for (const timer of activeWaitTimers) clearTimeout(timer);
		activeWaitTimers.clear();
		pendingForeground.clear();
		failureClaims.clear();
		heldLocks.clear();
		if (diagTimer) clearTimeout(diagTimer);
		pendingDiags.clear();
		for (const w of cWatchers) {
			try {
				w.close();
			} catch {
				/* ignore */
			}
		}
		cWatchers = [];
	});
	pi.on("session_shutdown", async () => {
		for (const unsub of unsubscribers) {
			try {
				unsub();
			} catch {
				/* ignore */
			}
		}
	});
}
