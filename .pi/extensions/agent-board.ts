/**
 * agent-board — always-visible, interactive background-agent board.
 *
 * Three surfaces, all driven by @tintinweb/pi-subagents lifecycle events
 * (`pi.events.emit("subagents:*")`) and its JSONL transcript files:
 *
 *  1. Persistent scorecard (widget above the editor). One compact, colored
 *     line per tracked agent. Registered once per session via
 *     `ctx.ui.setWidget("agent-board", factory, { placement: "aboveEditor" })`
 *     and only ever updated by calling the widget component's `invalidate()`
 *     (plus `tui.requestRender()`) when an event arrives. It never
 *     disappears while any agent is live or in recent history.
 *  2. /board — interactive overlay list of every tracked agent, with a
 *     live spinner + live duration for running agents. Enter opens that
 *     agent's transcript, Esc closes the overlay.
 *  3. Split-screen transcript — overlay anchored to the RIGHT half of the
 *     terminal (conversation stays visible on the left), tailing the
 *     JSONL output file so new turns stream in live. ↑/↓ (or j/k) scroll,
 *     PgUp/PgDn page, Esc returns to the list overlay.
 *
 * State is tracked purely from events — the board shares NO state with the
 * orchestrator extension. Event handlers carry no session ctx, so the
 * scorecard widget is (re)registered on `session_start`; the module is
 * re-evaluated per session and unsubscribes on `session_shutdown`.
 *
 * Transcript files live at
 *   {os.tmpdir()}/pi-subagents-{uid}/{encodeCwd(cwd)}/{sessionId}/tasks/{agentId}.output
 * (output-file.ts). The board does not know the subagent's sessionId, so it
 * globs `tasks/{agentId}.output` under the encoded-cwd directory and tails it.
 */

import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import type { ExtensionAPI, ExtensionCommandContext, Theme } from "@earendil-works/pi-coding-agent";
import {
	Key,
	matchesKey,
	truncateToWidth,
	visibleWidth,
	wrapTextWithAnsi,
	type Component,
	type TUI,
} from "@earendil-works/pi-tui";

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------

type AgentStatus = "queued" | "running" | "completed" | "steered" | "error" | "stopped" | "aborted";

/** Payload shape of subagents:created / started / completed / failed events. */
interface AgentEvent {
	id: string;
	type: string;
	description: string;
	status?: AgentStatus;
	result?: string;
	error?: string;
	toolUses?: number;
	durationMs?: number;
	tokens?: { input?: number; output?: number; total?: number };
}

interface AgentEntry {
	id: string;
	type: string;
	description: string;
	status: AgentStatus;
	createdAt: number;
	startedAt?: number;
	completedAt?: number;
	durationMs?: number;
	toolUses?: number;
	tokens?: AgentEvent["tokens"];
	error?: string;
	result?: string;
	steers: number;
}

interface BoardState {
	agents: AgentEntry[];
	revision: number;
}

/** One semantic chunk of a parsed transcript entry (before width wrapping). */
type TranscriptChunk = { kind: "user" | "assistant" | "tool" | "toolResult"; text: string };

const ACTIVE_STATUSES: ReadonlySet<string> = new Set(["queued", "running"]);
const FAILED_STATUSES: ReadonlySet<string> = new Set(["error", "stopped", "aborted"]);
const SPINNER_FRAMES = ["◐", "◓", "◑", "◒"] as const;
/** Finished agents kept in the board history (oldest dropped beyond this). */
const MAX_HISTORY = 40;
/** Max rows rendered by the scorecard widget. */
const MAX_SCORECARD_ROWS = 6;
/** Scorecard collapses to a single-line summary below this width. */
const SCORECARD_NARROW_WIDTH = 60;
/** Live-update tick for the interactive overlays (spinner + duration). */
const TICK_MS = 400;
/** Transcript tail poll interval. */
const TAIL_MS = 700;

function isActive(a: AgentEntry): boolean {
	return ACTIVE_STATUSES.has(a.status);
}

function isFailed(a: AgentEntry): boolean {
	return FAILED_STATUSES.has(a.status);
}

function encodeCwd(cwd: string): string {
	return cwd.replace(/[/\\]/g, "-").replace(/^[A-Za-z]:-/, "").replace(/^-+/, "");
}

/** Glob for the agent's transcript under {tmp}/pi-subagents-{uid}/{encoded-cwd}/** */
function findTranscriptFile(agentId: string): string | undefined {
	const root = path.join(os.tmpdir(), `pi-subagents-${process.getuid?.() ?? 0}`);
	const base = path.join(root, encodeCwd(process.cwd()));
	let entries: fs.Dirent[];
	try {
		entries = fs.readdirSync(base, { recursive: true, withFileTypes: true });
	} catch {
		return undefined;
	}
	const target = `${agentId}.output`;
	for (const entry of entries) {
		if (entry.isFile() && entry.name === target) {
			return path.join(entry.parentPath, entry.name);
		}
	}
	return undefined;
}

// ---------------------------------------------------------------------------
// Formatting helpers
// ---------------------------------------------------------------------------

function formatDuration(ms: number): string {
	const total = Math.max(0, Math.floor(ms / 1000));
	if (total < 60) return `${total}s`;
	const m = Math.floor(total / 60);
	if (m < 60) return `${m}m ${total % 60}s`;
	const h = Math.floor(m / 60);
	return `${h}h ${m % 60}m`;
}

function liveDurationMs(a: AgentEntry): number {
	if (a.completedAt !== undefined) return a.completedAt - (a.startedAt ?? a.createdAt);
	if (a.startedAt !== undefined) return Date.now() - a.startedAt;
	return 0;
}

function formatTokens(n: number | undefined): string {
	if (n === undefined || !Number.isFinite(n) || n <= 0) return "";
	if (n >= 1000) return `${(n / 1000).toFixed(1).replace(/\.0$/, "")}k`;
	return String(n);
}

/** Colored status glyph for an agent. `frame` rotates the running spinner. */
function statusGlyph(theme: Theme, a: AgentEntry, frame = 0): string {
	if (isActive(a)) return theme.fg("warning", SPINNER_FRAMES[frame % SPINNER_FRAMES.length] ?? "◐");
	if (isFailed(a)) return theme.fg("error", "✗");
	return theme.fg("success", "✓");
}

function statusLabel(a: AgentEntry): string {
	if (isActive(a)) return a.status; // queued | running
	if (a.status === "error") return a.error ? `error: ${a.error}` : "error";
	return a.status; // completed | steered | stopped | aborted
}

/** Extract readable text from pi message content (string or content blocks). */
function extractText(content: unknown): string {
	if (typeof content === "string") return content;
	if (!Array.isArray(content)) return "";
	const parts: string[] = [];
	for (const block of content) {
		if (!block || typeof block !== "object") continue;
		const b = block as { type?: unknown; text?: unknown; content?: unknown };
		if (b.type === "text" && typeof b.text === "string") {
			parts.push(b.text);
		} else if (b.type === "tool_result") {
			const nested = extractText(b.content);
			if (nested) parts.push(nested);
		}
	}
	return parts.join("\n");
}

/** One-line summary of an assistant tool_use block: `name {json args}`. */
function toolCallSummary(block: { name?: unknown; input?: unknown }): string {
	const name = typeof block.name === "string" ? block.name : "?";
	let input = "";
	try {
		input = JSON.stringify(block.input ?? {});
	} catch {
		input = "";
	}
	if (input.length > 100) input = `${input.slice(0, 100)}…`;
	return `${name} ${input}`;
}

function parseTranscriptLine(raw: string, out: TranscriptChunk[]): void {
	let obj: { type?: unknown; message?: unknown };
	try {
		obj = JSON.parse(raw) as { type?: unknown; message?: unknown };
	} catch {
		return;
	}
	if (!obj || typeof obj !== "object" || !obj.message) return;
	const msg = obj.message as { role?: unknown; content?: unknown };
	const content = msg.content;
	if (obj.type === "assistant") {
		if (Array.isArray(content)) {
			for (const block of content) {
				if (!block || typeof block !== "object") continue;
				const b = block as { type?: unknown; text?: unknown; name?: unknown; input?: unknown };
				if (b.type === "text" && typeof b.text === "string") {
					out.push({ kind: "assistant", text: b.text });
				} else if (b.type === "tool_use") {
					out.push({ kind: "tool", text: toolCallSummary(b) });
				}
			}
		} else if (typeof content === "string" && content.trim() !== "") {
			out.push({ kind: "assistant", text: content });
		}
		return;
	}
	if (obj.type === "user") {
		const text = extractText(content);
		if (text.trim() !== "") out.push({ kind: "user", text });
		return;
	}
	if (obj.type === "toolResult") {
		const text = extractText(content);
		if (text.trim() !== "") out.push({ kind: "toolResult", text });
	}
}

/** Wrap a chunk into display lines with a styled prefix; all lines ≤ width. */
function chunkToLines(theme: Theme, chunk: TranscriptChunk, width: number, lines: string[]): void {
	const prefix =
		chunk.kind === "user"
			? theme.fg("muted", "❯ ")
			: chunk.kind === "tool"
				? theme.fg("accent", "▸ tool ")
				: chunk.kind === "toolResult"
					? theme.fg("dim", "↩ ")
					: "";
	const prefixWidth = visibleWidth(prefix);
	if (prefixWidth >= width) {
		lines.push(truncateToWidth(prefix + chunk.text, width, "…"));
		return;
	}
	const wrapped = wrapTextWithAnsi(chunk.text, Math.max(1, width - prefixWidth));
	if (wrapped.length === 0) {
		lines.push(truncateToWidth(prefix, width, "…"));
		return;
	}
	const continuation = " ".repeat(prefixWidth);
	for (let i = 0; i < wrapped.length; i++) {
		lines.push(`${i === 0 ? prefix : continuation}${wrapped[i] ?? ""}`);
	}
}

// ---------------------------------------------------------------------------
// Scorecard widget (persistent, above the editor)
// ---------------------------------------------------------------------------

class ScorecardWidget implements Component {
	private readonly theme: Theme;
	private readonly getState: () => BoardState;
	private cachedWidth?: number;
	private cachedRevision?: number;
	private cachedLines?: string[];

	constructor(theme: Theme, getState: () => BoardState) {
		this.theme = theme;
		this.getState = getState;
	}

	invalidate(): void {
		this.cachedWidth = undefined;
		this.cachedRevision = undefined;
		this.cachedLines = undefined;
	}

	render(width: number): string[] {
		const state = this.getState();
		if (
			this.cachedLines !== undefined &&
			this.cachedWidth === width &&
			this.cachedRevision === state.revision
		) {
			return this.cachedLines;
		}
		this.cachedWidth = width;
		this.cachedRevision = state.revision;
		this.cachedLines = this.buildLines(width, state.agents);
		return this.cachedLines;
	}

	private buildLines(width: number, agents: AgentEntry[]): string[] {
		const th = this.theme;
		if (agents.length === 0) {
			return [truncateToWidth(th.fg("dim", "agent board — no background agents"), width, "…")];
		}
		if (width < SCORECARD_NARROW_WIDTH) {
			return [truncateToWidth(this.summaryLine(th, agents), width, "…")];
		}
		const active = agents.filter(isActive);
		const finished = agents.filter((a) => !isActive(a));
		const shown = [...active, ...finished].slice(0, MAX_SCORECARD_ROWS);
		const lines: string[] = [];
		for (const a of shown) {
			lines.push(this.agentLine(th, a, width));
		}
		const hidden = agents.length - shown.length;
		if (hidden > 0) {
			lines.push(truncateToWidth(th.fg("dim", `… +${hidden} more — press /board`), width, "…"));
		}
		return lines;
	}

	private summaryLine(th: Theme, agents: AgentEntry[]): string {
		const running = agents.filter(isActive).length;
		const done = agents.filter((a) => !isActive(a) && !isFailed(a)).length;
		const failed = agents.filter(isFailed).length;
		const parts: string[] = [];
		if (running > 0) parts.push(th.fg("warning", `◐ ${running} running`));
		if (done > 0) parts.push(th.fg("success", `✓ ${done} done`));
		if (failed > 0) parts.push(th.fg("error", `✗ ${failed} failed`));
		return `agents: ${parts.join("  ") || th.fg("dim", "idle")}`;
	}

	private agentLine(th: Theme, a: AgentEntry, width: number): string {
		const glyph = statusGlyph(th, a);
		const desc = a.description.trim() !== "" ? a.description : a.id;
		const type = th.fg("muted", a.type);
		const dur = th.fg("dim", formatDuration(liveDurationMs(a)));
		return truncateToWidth(`${glyph} ${desc}  ${type} ${th.fg("dim", "·")} ${dur}`, width, "…");
	}
}

// ---------------------------------------------------------------------------
// Interactive agent list overlay (/board)
// ---------------------------------------------------------------------------

class AgentsListComponent implements Component {
	private readonly tui: TUI;
	private readonly theme: Theme;
	private readonly getState: () => BoardState;
	private readonly done: (id: string | null) => void;
	private selected = 0;
	private frame = 0;
	private timer?: ReturnType<typeof setInterval>;
	private cachedWidth?: number;
	private cachedRevision?: number;
	private cachedFrame?: number;
	private cachedLines?: string[];

	constructor(tui: TUI, theme: Theme, getState: () => BoardState, done: (id: string | null) => void) {
		this.tui = tui;
		this.theme = theme;
		this.getState = getState;
		this.done = done;
		this.timer = setInterval(() => {
			this.frame++;
			this.invalidate();
			this.tui.requestRender();
		}, TICK_MS);
	}

	dispose(): void {
		if (this.timer !== undefined) clearInterval(this.timer);
		this.timer = undefined;
	}

	invalidate(): void {
		this.cachedWidth = undefined;
		this.cachedRevision = undefined;
		this.cachedFrame = undefined;
		this.cachedLines = undefined;
	}

	handleInput(data: string): void {
		const items = this.getState().agents;
		const n = items.length;
		if (matchesKey(data, Key.up)) {
			this.selected = Math.max(0, this.selected - 1);
		} else if (matchesKey(data, Key.down)) {
			this.selected = Math.min(Math.max(0, n - 1), this.selected + 1);
		} else if (matchesKey(data, Key.enter) || matchesKey(data, Key.return)) {
			const agent = items[this.selected];
			if (agent) this.done(agent.id);
			return;
		} else if (matchesKey(data, Key.escape)) {
			this.done(null);
			return;
		} else {
			return;
		}
		this.invalidate();
		this.tui.requestRender();
	}

	render(width: number): string[] {
		const state = this.getState();
		if (
			this.cachedLines !== undefined &&
			this.cachedWidth === width &&
			this.cachedRevision === state.revision &&
			this.cachedFrame === this.frame
		) {
			return this.cachedLines;
		}
		this.cachedWidth = width;
		this.cachedRevision = state.revision;
		this.cachedFrame = this.frame;
		this.cachedLines = this.buildLines(width, state.agents);
		return this.cachedLines;
	}

	private buildLines(width: number, agents: AgentEntry[]): string[] {
		const th = this.theme;
		const rows = Math.max(8, this.tui.terminal.rows - 4);
		const lines: string[] = [];

		const title = agents.length === 0
			? th.fg("accent", "▣ Background agents")
			: th.fg("accent", `▣ Background agents (${agents.length})`);
		lines.push(truncateToWidth(title, width, "…"));
		lines.push(truncateToWidth(th.fg("dim", "enter: transcript  ·  esc: close"), width, "…"));
		lines.push("");

		if (agents.length === 0) {
			lines.push(th.fg("dim", "no agents"));
			while (lines.length < rows - 1) lines.push("");
			lines.push(truncateToWidth(th.fg("dim", "↑↓ navigate · enter open transcript · esc close"), width, "…"));
			return lines;
		}

		this.selected = Math.min(Math.max(0, this.selected), agents.length - 1);
		const bodyViewport = Math.max(1, rows - 4);
		const maxScroll = Math.max(0, agents.length - bodyViewport);
		const first = Math.min(this.selected, maxScroll);
		const visible = agents.slice(first, first + bodyViewport);

		for (let i = 0; i < visible.length; i++) {
			const agent = visible[i]!;
			const index = first + i;
			const prefix = index === this.selected ? th.fg("accent", "▸") : " ";
			lines.push(this.agentLine(th, agent, width, prefix));
		}
		while (lines.length < rows - 1) lines.push("");

		let scroll = "";
		if (maxScroll > 0) {
			const atTop = first === 0;
			const atBottom = first >= maxScroll;
			scroll = ` ${th.fg("dim", `${atTop ? "·" : "↑"} ${first + 1}-${first + visible.length}/${agents.length} ${atBottom ? "·" : "↓"}`)}`;
		}
		lines.push(truncateToWidth(th.fg("dim", "↑↓ navigate · enter open transcript · esc close") + scroll, width, "…"));
		return lines;
	}

	private agentLine(th: Theme, a: AgentEntry, width: number, prefix: string): string {
		const glyph = statusGlyph(th, a, this.frame);
		const desc = a.description.trim() !== "" ? a.description : a.id;
		const type = th.fg("muted", a.type);
		const duration = formatDuration(liveDurationMs(a));
		const status = isActive(a)
			? th.fg("warning", `running · ${duration}`)
			: isFailed(a)
				? th.fg("error", `${a.status} · ${duration}`)
				: th.fg("success", `${a.status} · ${duration}`);
		const right = `${type}  ${status}`;
		const leftWidth = Math.max(1, width - visibleWidth(` ${right}`) - 2);
		const left = truncateToWidth(`${prefix} ${glyph} ${desc}`, leftWidth, "…");
		return truncateToWidth(`${left}  ${right}`, width, "…");
	}
}

// ---------------------------------------------------------------------------
// Split-screen transcript overlay (right half)
// ---------------------------------------------------------------------------

class TranscriptOverlay implements Component {
	private readonly tui: TUI;
	private readonly theme: Theme;
	private readonly agentId: string;
	private readonly getState: () => BoardState;
	private readonly done: () => void;
	private scrollOffset = 0;
	private atBottom = true;
	private bodyViewport = 10;
	private frame = 0;
	private tailRevision = 0;
	private timer?: ReturnType<typeof setInterval>;
	private filePath?: string;
	private lastParsed = 0;
	private chunks: TranscriptChunk[] = [];
	private lines: string[] = [];
	private linesWidth = 0;
	private cachedWidth?: number;
	private cachedRevision?: number;
	private cachedTailRevision?: number;
	private cachedFrame?: number;
	private cachedLines?: string[];

	constructor(
		tui: TUI,
		theme: Theme,
		getState: () => BoardState,
		agentId: string,
		done: () => void,
	) {
		this.tui = tui;
		this.theme = theme;
		this.getState = getState;
		this.agentId = agentId;
		this.done = done;
		this.tail();
		this.timer = setInterval(() => {
			this.tail();
			this.frame++;
			this.invalidate();
			this.tui.requestRender();
		}, TAIL_MS);
	}

	dispose(): void {
		if (this.timer !== undefined) clearInterval(this.timer);
		this.timer = undefined;
	}

	invalidate(): void {
		this.cachedWidth = undefined;
		this.cachedRevision = undefined;
		this.cachedTailRevision = undefined;
		this.cachedFrame = undefined;
		this.cachedLines = undefined;
	}

	/** Re-read the JSONL transcript file and append any new chunks. */
	private tail(): void {
		if (!this.filePath) {
			this.filePath = findTranscriptFile(this.agentId);
			if (!this.filePath) return; // still queued / file not created yet
		}
		let raw: string;
		try {
			raw = fs.readFileSync(this.filePath, "utf8");
		} catch {
			this.filePath = undefined; // vanished (cleanup) — re-glob on next tick
			return;
		}
		const rawLines = raw.split("\n");
		// Watermark on the last NON-empty line: the trailing empty element from
		// split() would otherwise advance lastParsed past the slot where the
		// next appended line lands, silently dropping it.
		let lastContent = rawLines.length - 1;
		while (lastContent >= 0 && rawLines[lastContent]!.trim() === "") lastContent--;
		if (lastContent < this.lastParsed) return;
		const before = this.chunks.length;
		for (let i = this.lastParsed; i <= lastContent; i++) {
			const line = rawLines[i]!.trim();
			if (line !== "") parseTranscriptLine(line, this.chunks);
		}
		this.lastParsed = lastContent + 1;
		if (this.chunks.length !== before) {
			this.tailRevision++;
			this.lines = []; // wrapped lines are stale
		}
	}

	handleInput(data: string): void {
		const total = this.lines.length;
		const maxScroll = Math.max(0, total - this.bodyViewport);
		if (matchesKey(data, Key.up) || matchesKey(data, "k")) {
			this.scrollOffset = Math.max(0, this.scrollOffset - 1);
			this.atBottom = false;
		} else if (matchesKey(data, Key.down) || matchesKey(data, "j")) {
			this.scrollOffset = Math.min(maxScroll, this.scrollOffset + 1);
			this.atBottom = this.scrollOffset >= maxScroll;
		} else if (matchesKey(data, Key.pageUp)) {
			this.scrollOffset = Math.max(0, this.scrollOffset - this.bodyViewport);
			this.atBottom = false;
		} else if (matchesKey(data, Key.pageDown)) {
			this.scrollOffset = Math.min(maxScroll, this.scrollOffset + this.bodyViewport);
			this.atBottom = this.scrollOffset >= maxScroll;
		} else if (matchesKey(data, Key.home)) {
			this.scrollOffset = 0;
			this.atBottom = false;
		} else if (matchesKey(data, Key.end)) {
			this.scrollOffset = maxScroll;
			this.atBottom = true;
		} else if (matchesKey(data, Key.escape)) {
			this.done();
			return;
		} else {
			return;
		}
		this.invalidate();
		this.tui.requestRender();
	}

	render(width: number): string[] {
		const state = this.getState();
		if (
			this.cachedLines !== undefined &&
			this.cachedWidth === width &&
			this.cachedRevision === state.revision &&
			this.cachedTailRevision === this.tailRevision &&
			this.cachedFrame === this.frame
		) {
			return this.cachedLines;
		}
		this.cachedWidth = width;
		this.cachedRevision = state.revision;
		this.cachedTailRevision = this.tailRevision;
		this.cachedFrame = this.frame;
		this.cachedLines = this.buildLines(width, state.agents);
		return this.cachedLines;
	}

	private buildLines(width: number, agents: AgentEntry[]): string[] {
		const th = this.theme;
		const agent = agents.find((a) => a.id === this.agentId);

		if (this.linesWidth !== width || this.lines.length === 0) {
			this.lines = [];
			for (const chunk of this.chunks) chunkToLines(th, chunk, Math.max(1, width), this.lines);
			this.linesWidth = width;
		}

		const rows = Math.max(6, this.tui.terminal.rows - 2);
		const header = this.renderHeader(th, agent, width);
		const footer = this.renderFooter(th, agent, width);
		this.bodyViewport = Math.max(1, rows - header.length - footer.length);

		const maxScroll = Math.max(0, this.lines.length - this.bodyViewport);
		if (this.atBottom) this.scrollOffset = maxScroll;
		else this.scrollOffset = Math.min(this.scrollOffset, maxScroll);

		const visible = this.lines.slice(this.scrollOffset, this.scrollOffset + this.bodyViewport);
		const body: string[] = [...visible];
		while (body.length < this.bodyViewport) body.push("");

		return [...header, ...body, ...footer];
	}

	private renderHeader(th: Theme, agent: AgentEntry | undefined, width: number): string[] {
		const title = agent
			? `${agent.description.trim() !== "" ? agent.description : agent.id} (${agent.type})`
			: `agent ${this.agentId}`;
		const head = truncateToWidth(`${th.fg("accent", "▣")} ${th.fg("text", title)}`, width, "…");

		let status: string;
		if (!agent) {
			status = th.fg("dim", "unknown agent");
		} else if (isActive(agent)) {
			status = `${th.fg("warning", `◐ ${agent.status} · ${formatDuration(liveDurationMs(agent))}`)}${agent.toolUses ? th.fg("dim", ` · ${agent.toolUses} tool uses`) : ""}`;
		} else if (isFailed(agent)) {
			status = `${th.fg("error", `✗ ${statusLabel(agent)}`)}${th.fg("dim", ` · ${formatDuration(liveDurationMs(agent))}`)}`;
		} else {
			status = `${th.fg("success", `✓ ${agent.status} · ${formatDuration(liveDurationMs(agent))}`)}${agent.toolUses ? th.fg("dim", ` · ${agent.toolUses} tool uses`) : ""}`;
		}
		const tokens = agent?.tokens?.total !== undefined ? ` · ${formatTokens(agent.tokens.total)} tokens` : "";
		const sub = truncateToWidth(` ${status}${th.fg("dim", tokens)}${th.fg("dim", `  id ${this.agentId}`)}`, width, "…");
		return [head, sub];
	}

	private renderFooter(th: Theme, _agent: AgentEntry | undefined, width: number): string[] {
		const total = this.lines.length;
		const pos = total === 0 ? "0/0" : `${Math.min(this.scrollOffset + this.bodyViewport, total)}/${total}`;
		let hints: string;
		if (this.filePath === undefined && this.chunks.length === 0) {
			hints = th.fg("dim", "no transcript yet — waiting for output…");
		} else if (total === 0) {
			hints = th.fg("dim", "transcript empty");
		} else {
			hints = th.fg("dim", "↑↓/jk scroll · PgUp/PgDn page · esc back");
		}
		return [truncateToWidth(`${hints}  ${th.fg("dim", `[${pos}]`)}`, width, "…")];
	}
}

// ---------------------------------------------------------------------------
// Board plumbing
// ---------------------------------------------------------------------------

const agents = new Map<string, AgentEntry>();

function getOrCreate(e: { id: string; type: string; description: string }): AgentEntry {
	let entry = agents.get(e.id);
	if (!entry) {
		entry = {
			id: e.id,
			type: e.type,
			description: e.description,
			status: "queued",
			createdAt: Date.now(),
			steers: 0,
		};
		agents.set(e.id, entry);
	}
	return entry;
}

function sortedAgents(): AgentEntry[] {
	const active: AgentEntry[] = [];
	const finished: AgentEntry[] = [];
	for (const a of agents.values()) {
		if (isActive(a)) active.push(a);
		else finished.push(a);
	}
	active.sort((a, b) => a.createdAt - b.createdAt);
	finished.sort((a, b) => (b.completedAt ?? b.createdAt) - (a.completedAt ?? a.createdAt));
	return [...active, ...finished];
}

function trimHistory(): void {
	const finished = [...agents.values()]
		.filter((a) => !isActive(a))
		.sort((a, b) => (b.completedAt ?? 0) - (a.completedAt ?? 0));
	for (const a of finished.slice(MAX_HISTORY)) agents.delete(a.id);
}

function applyTerminal(a: AgentEntry, e: AgentEvent): void {
	a.completedAt = Date.now();
	if (e.durationMs !== undefined) a.durationMs = e.durationMs;
	if (e.toolUses !== undefined) a.toolUses = e.toolUses;
	if (e.tokens !== undefined) a.tokens = e.tokens;
	if (e.error !== undefined) a.error = e.error;
	if (e.result !== undefined) a.result = e.result;
	trimHistory();
}

async function showAgentsList(ctx: ExtensionCommandContext, getState: () => BoardState): Promise<void> {
	// Loop re-opens a FRESH list instance after a transcript closes, so the
	// "back" navigation never reuses a disposed component.
	for (;;) {
		const choice = await ctx.ui.custom<string | null>(
			(tui, theme, _kb, done) => new AgentsListComponent(tui, theme, getState, (id) => done(id)),
			{
				overlay: true,
				overlayOptions: { anchor: "center", width: "80%", minWidth: 44, maxHeight: "90%", margin: 1 },
			},
		);
		if (!choice) return;
		await showTranscript(ctx, getState, choice);
	}
}

async function showTranscript(
	ctx: ExtensionCommandContext,
	getState: () => BoardState,
	agentId: string,
): Promise<void> {
	await ctx.ui.custom<void>(
		(tui, theme, _kb, done) => new TranscriptOverlay(tui, theme, getState, agentId, () => done()),
		{
			overlay: true,
			overlayOptions: {
				anchor: "right-center",
				width: "50%",
				minWidth: 40,
				maxHeight: "100%",
				margin: 1,
			},
		},
	);
}

export default function agentBoard(pi: ExtensionAPI): void {
	const unsubscribers: Array<() => void> = [];
	let revision = 0;
	let scorecardTui: TUI | null = null;
	let scorecardWidget: ScorecardWidget | null = null;

	const getState = (): BoardState => ({ agents: sortedAgents(), revision });

	/** Bump the board revision and refresh the persistent scorecard. */
	function refresh(): void {
		revision++;
		scorecardWidget?.invalidate();
		scorecardTui?.requestRender();
	}

	function onCreated(raw: unknown): void {
		const e = raw as AgentEvent;
		if (!e || typeof e.id !== "string") return;
		const entry = getOrCreate(e);
		if (!isActive(entry)) entry.status = "queued";
		refresh();
	}

	function onStarted(raw: unknown): void {
		const e = raw as AgentEvent;
		if (!e || typeof e.id !== "string") return;
		const entry = getOrCreate(e);
		entry.status = "running";
		entry.startedAt ??= Date.now();
		refresh();
	}

	function onCompleted(raw: unknown): void {
		const e = raw as AgentEvent;
		if (!e || typeof e.id !== "string") return;
		const entry = getOrCreate(e);
		if (e.status !== undefined) entry.status = e.status;
		else entry.status = "completed";
		applyTerminal(entry, e);
		refresh();
	}

	function onFailed(raw: unknown): void {
		const e = raw as AgentEvent;
		if (!e || typeof e.id !== "string") return;
		const entry = getOrCreate(e);
		if (e.status !== undefined) entry.status = e.status;
		else entry.status = "error";
		applyTerminal(entry, e);
		refresh();
	}

	function onSteered(raw: unknown): void {
		const e = raw as { id?: unknown };
		if (!e || typeof e.id !== "string") return;
		const entry = agents.get(e.id);
		if (entry) entry.steers += 1;
		refresh();
	}

	// Track agents WITHOUT sharing state with the orchestrator: pure event
	// listeners on the shared bus. The handlers carry no session ctx, so the
	// scorecard is registered on session_start instead.
	unsubscribers.push(pi.events.on("subagents:created", onCreated));
	unsubscribers.push(pi.events.on("subagents:started", onStarted));
	unsubscribers.push(pi.events.on("subagents:completed", onCompleted));
	unsubscribers.push(pi.events.on("subagents:failed", onFailed));
	unsubscribers.push(pi.events.on("subagents:steered", onSteered));

	// Persistent scorecard — registered once per session, updated only via
	// invalidate() on events. Never cleared while agents are live/historic.
	pi.on("session_start", (_event, ctx) => {
		ctx.ui.setWidget(
			"agent-board",
			(tui, theme) => {
				scorecardTui = tui;
				scorecardWidget = new ScorecardWidget(theme, getState);
				return scorecardWidget;
			},
			{ placement: "aboveEditor" },
		);
	});

	pi.on("session_shutdown", async () => {
		for (const unsub of unsubscribers) {
			try {
				unsub();
			} catch {
				/* ignore */
			}
		}
		unsubscribers.length = 0;
	});

	pi.registerCommand("board", {
		description: "Open the background-agent board (scorecard, list, transcripts)",
		handler: async (_args, ctx) => {
			if (ctx.mode !== "tui") {
				ctx.ui.notify("Agent board requires the TUI. Start pi interactively.", "warning");
				return;
			}
			await showAgentsList(ctx, getState);
		},
	});
}

// Test-only escape hatch: exports the pure logic for direct import (Node type
// stripping) without going through the pi extension API. Inert when pi loads
// the extension — only the default export is consumed.
export const __test = {
	encodeCwd,
	findTranscriptFile,
	formatDuration,
	formatTokens,
	statusLabel,
	parseTranscriptLine,
	chunkToLines,
	ScorecardWidget,
	AgentsListComponent,
	TranscriptOverlay,
};
