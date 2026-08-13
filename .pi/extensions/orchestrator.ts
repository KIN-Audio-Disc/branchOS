/**
 * KIN Orchestrator companion extension.
 *
 * Sits on top of @tintinweb/pi-subagents (the agent machinery) and adds the
 * KIN workflow layer:
 *
 *  1. `dispatch` — spawn a project subagent with a STRUCTURED CONTRACT
 *     (creates / modifies / locks / excludes / deliverables) and a hard-fail
 *     envelope: any failure surfaces as an explicit report with status, error,
 *     partial output, and deliverables verification. No silent successes.
 *  2. Failure listener — `subagents:failed` events push a structured
 *     <task-failure> message (plus a TUI error toast) into the main session
 *     so a failing background agent is never silent.
 *
 * Foreground dispatch waits for the terminal event with a timeout; on timeout
 * or user abort the agent CONTINUES in background and the result reports its
 * id. Background dispatch returns immediately and the subagents extension's
 * own completion notifications take over.
 */

import * as fs from "node:fs";
import * as path from "node:path";
import { randomUUID } from "node:crypto";
import type { ExtensionAPI } from "@earendil-works/pi-coding-agent";
import { CONFIG_DIR_NAME, parseFrontmatter } from "@earendil-works/pi-coding-agent";
import { Text } from "@earendil-works/pi-tui";
import { Type } from "typebox";

const RPC_READY_TIMEOUT_MS = 5000;
const DEFAULT_WAIT_TIMEOUT_S = 900;

// ---------------------------------------------------------------------------
// Agent discovery (project agents only — this harness serves this project)
// ---------------------------------------------------------------------------

interface ProjectAgent {
	name: string;
	description: string;
	filePath: string;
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
		agents.push({
			name: frontmatter.name ?? entry.name.replace(/\.md$/, ""),
			description: frontmatter.description ?? "",
			filePath,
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
// agentId -> resolver for foreground waits (dedupes the failure listener)
const pendingForeground = new Map<string, { resolve: () => void; timer: NodeJS.Timeout; status: "waiting" | "settled" }>();
const unsubscribers: Array<() => void> = [];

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

/** RPC spawn with a reply envelope. */
function rpcSpawn(
	pi: ExtensionAPI,
	type: string,
	prompt: string,
	options: Record<string, unknown>,
): Promise<{ id: string }> {
	return new Promise((resolve, reject) => {
		const requestId = randomUUID();
		const unsub = pi.events.on(`subagents:rpc:spawn:reply:${requestId}`, (raw: unknown) => {
			unsub();
			const reply = raw as { success: boolean; data?: { id: string }; error?: string };
			if (reply.success && reply.data) resolve(reply.data);
			else reject(new Error(reply.error ?? "spawn failed"));
		});
		pi.events.emit("subagents:rpc:spawn", { requestId, type, prompt, options });
		setTimeout(() => {
			unsub();
			reject(new Error("spawn timed out (no reply from pi-subagents)"));
		}, 15000);
	});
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

/** Wait for the terminal event (completed | failed) of a specific agent id. */
function waitForTerminal(
	pi: ExtensionAPI,
	agentId: string,
	timeoutMs: number,
): Promise<TerminalEvent> {
	return new Promise((resolve) => {
		let timer: NodeJS.Timeout | undefined;
		let done = false;
		const finish = (event: TerminalEvent) => {
			if (done) return;
			done = true;
			if (timer) clearTimeout(timer);
			unsubCompleted();
			unsubFailed();
			pendingForeground.delete(agentId);
			resolve(event);
		};
		const onCompleted = (raw: unknown) => {
			const e = raw as TerminalEvent;
			if (e.id === agentId) finish(e);
		};
		const onFailed = (raw: unknown) => {
			const e = raw as TerminalEvent;
			if (e.id === agentId) finish(e);
		};
		const unsubCompleted = pi.events.on("subagents:completed", onCompleted);
		const unsubFailed = pi.events.on("subagents:failed", onFailed);
		timer = setTimeout(() => {
			if (done) return;
			done = true;
			unsubCompleted();
			unsubFailed();
			pendingForeground.delete(agentId);
			resolve({ id: agentId, type: "", description: "", status: "wait-timeout" });
		}, timeoutMs);
		pendingForeground.set(agentId, {
			resolve: () => finish({ id: agentId, type: "", description: "", status: "aborted" }),
			timer,
			status: "waiting",
		});
	});
}

/** Verify contract creates/modifies landed on disk. */
function verifyDeliverables(cwd: string, contract: Contract): { missing: string[]; present: string[] } {
	const missing: string[] = [];
	const present: string[] = [];
	for (const rel of [...(contract.creates ?? []), ...(contract.modifies ?? [])]) {
		if (!rel) continue;
		const abs = path.resolve(cwd, rel);
		if (fs.existsSync(abs)) present.push(rel);
		else missing.push(rel);
	}
	return { missing, present };
}

function formatTokens(n: number): string {
	if (n < 1000) return String(n);
	if (n < 10000) return `${(n / 1000).toFixed(1)}k`;
	return `${Math.round(n / 1000)}k`;
}

function formatUsage(tokens?: TerminalEvent["tokens"]): Record<string, unknown> | undefined {
	if (!tokens) return undefined;
	return { input: tokens.input, output: tokens.output, cacheRead: 0, cacheWrite: 0, cost: 0 };
}

function failureReport(e: TerminalEvent): string {
	const parts = [`Subagent FAILED (${e.status})`, `agent: ${e.type}`, `id: ${e.id}`];
	if (e.description) parts.push(`description: ${e.description}`);
	if (e.error) parts.push(`error: ${e.error}`);
	const result = e.result?.trim();
	if (result) parts.push(`agent output:\n${result.slice(-2000)}`);
	return parts.join("\n");
}

export default function (pi: ExtensionAPI) {
	// --- RPC readiness ------------------------------------------------
	unsubscribers.push(pi.events.on("subagents:ready", () => signalRpcReady()));

	// --- Failure listener: never silent --------------------------------
	unsubscribers.push(
		pi.events.on("subagents:failed", (raw: unknown) => {
			const e = raw as TerminalEvent;
			// A foreground dispatch is already reporting this failure inline.
			if (pendingForeground.has(e.id)) return;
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
					details: { id: e.id, type: e.type, status: e.status, error: e.error, result: e.result },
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
							"Single-writer resources held, e.g. ghidra:ap510l_cm4, jlink:AP510DLA-CBR, display_service tap",
					}),
				),
			),
			excludes: Type.Optional(Type.Array(Type.String({ description: "Scope boundaries — what the agent must NOT touch" }))),
			deliverables: Type.Optional(Type.Array(Type.String({ description: "Measurable outputs to verify on completion" }))),
			max_turns: Type.Optional(Type.Number({ description: "Cap on agent turns (overrides agent default)" })),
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

			const contract: Contract = {
				creates: params.creates,
				modifies: params.modifies,
				locks: params.locks,
				excludes: params.excludes,
				deliverables: params.deliverables,
			};
			const prompt = buildDispatchPrompt(params.task, contract);
			const isBackground = params.run_in_background ?? false;
			const waitTimeoutMs = (params.wait_timeout_s ?? DEFAULT_WAIT_TIMEOUT_S) * 1000;

			// Spawn via the subagents RPC (model/thinking come from agent frontmatter).
			let id: string;
			try {
				const reply = await rpcSpawn(pi, params.agent, prompt, {
					description: params.description ?? params.task.slice(0, 60),
					isBackground,
					...(params.max_turns ? { maxTurns: params.max_turns } : {}),
				});
				id = reply.id;
			} catch (err) {
				throw new Error(`dispatch spawn failed: ${err instanceof Error ? err.message : String(err)}`);
			}

			const makeDetails = (extra: Record<string, unknown>) => ({
				id,
				agent: params.agent,
				background: isBackground,
				contract,
				...extra,
			});

			if (isBackground) {
				return {
					content: [
						{
							type: "text",
							text:
								`Dispatched ${params.agent} in background (id: ${id}). ` +
								`You will receive a completion/failure notification when it settles. ` +
								`You can also poll with get_subagent_result({ agent_id: "${id}" }) or steer it with steer_subagent.`,
						},
					],
					details: makeDetails({ status: "running" }),
				};
			}

			// Foreground: wait for the terminal event.
			const startedAt = Date.now();
			const event = await new Promise<TerminalEvent>((resolve) => {
				let settled = false;
				const finish = (e: TerminalEvent) => {
					if (settled) return;
					settled = true;
					resolve(e);
				};
				const abortHandler = () => {
					// User abort: keep the agent running in background.
					finish({ id, type: params.agent, description: params.description ?? "", status: "aborted" });
				};
				if (signal) {
					if (signal.aborted) abortHandler();
					else signal.addEventListener("abort", abortHandler, { once: true });
				}
				waitForTerminal(pi, id, waitTimeoutMs).then((e) => finish(e));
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
			const isErrorStatus = ["error", "stopped", "aborted"].includes(event.status);
			const { missing, present } = verifyDeliverables(ctx.cwd, contract);

			if (event.status === "wait-timeout") {
				return {
					content: [
						{
							type: "text",
							text:
								`Dispatch wait timed out after ${Math.round(waitTimeoutMs / 1000)}s — ` +
								`${params.agent} CONTINUED in background (id: ${id}). ` +
								`Poll with get_subagent_result({ agent_id: "${id}" }) or wait for the completion notification.`,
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
								`Poll with get_subagent_result({ agent_id: "${id}" }).`,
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
						deliverables: { present, missing },
						transcript: `.pi/output/agent-${id}.jsonl`,
					}),
				};
			}

			const finalOutput = (event.result ?? "").trim();
			const missingNote =
				missing.length > 0
					? `\n\n⚠ Contract files not found on disk: ${missing.join(", ")}` +
						(present.length > 0 ? ` (found: ${present.join(", ")})` : "")
					: "";
			return {
				content: [{ type: "text", text: `${finalOutput || "(no output)"}${missingNote}` }],
				details: makeDetails({
					status: "completed",
					elapsedSec: elapsed,
					toolUses: event.toolUses,
					usage,
					deliverables: { present, missing },
					transcript: `.pi/output/agent-${id}.jsonl`,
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
			if (meta.length) body += `\n${theme.fg("dim", meta.join(" · "))}`;
			return new Text(body, 0, 0);
		},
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
		for (const entry of pendingForeground.values()) clearTimeout(entry.timer);
		pendingForeground.clear();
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
