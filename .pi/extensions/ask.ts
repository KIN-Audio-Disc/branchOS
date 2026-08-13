/**
 * ask — decision/input tool for the orchestrator.
 *
 * A question box with options (label + subtext description), a multi-select
 * checkbox mode (pick several), and a "Type something…" custom answer for
 * anything not offered. Mirrors the Claude Code question UX.
 *
 * Modes:
 *  - single-select (default): ↑↓ navigate, Enter to pick, Esc to cancel.
 *  - multi-select (`multiSelect: true`): ↑↓ navigate, Space to toggle
 *    checkboxes, Enter to confirm the checked set, Esc to cancel.
 *  - custom: the last option ("Type something…") opens an inline editor whose
 *    text is returned as the answer; in multi-select it is returned alongside
 *    the checked options.
 *
 * The tool result's text is what the calling agent reads back, e.g.
 *   "User selected: 2. Reuse the SDK transport"
 *   "User selected: 1. A, 3. C — User also wrote: <text>"
 */

import type { ExtensionAPI } from "@earendil-works/pi-coding-agent";
import {
	Editor,
	type EditorTheme,
	Key,
	matchesKey,
	Text,
	visibleWidth,
	wrapTextWithAnsi,
} from "@earendil-works/pi-tui";
import { Type } from "typebox";

interface OptionWithDesc {
	label: string;
	description?: string;
}

interface AskDetails {
	question: string;
	options: string[];
	answer: string | string[] | null; // single: label; multi: labels
	wasCustom?: boolean;
	customText?: string;
	multi?: boolean;
}

const OptionSchema = Type.Object({
	label: Type.String({ description: "Display label for the option" }),
	description: Type.Optional(Type.String({ description: "Optional subtext shown below the label" })),
});

const AskParams = Type.Object({
	question: Type.String({ description: "The question to ask the user" }),
	options: Type.Array(OptionSchema, { description: "Options for the user to choose from" }),
	multiSelect: Type.Optional(
		Type.Boolean({ description: "Allow selecting several options (checkboxes) instead of one", default: false }),
	),
	allowCustom: Type.Optional(
		Type.Boolean({ description: "Offer a free-text 'other' answer", default: true }),
	),
});

export default function ask(pi: ExtensionAPI) {
	pi.registerTool({
		name: "ask",
		label: "Ask",
		description:
			"Ask the user a question and let them pick one or several options, or type a custom answer. Use when a decision needs user input to proceed.",
		parameters: AskParams,
		executionMode: "sequential",

		async execute(_toolCallId, params, _signal, _onUpdate, ctx) {
			const multi = params.multiSelect === true;
			const allowCustom = params.allowCustom !== false;
			const simpleOptions = params.options.map((o) => o.label);

			if (ctx.mode !== "tui") {
				return {
					content: [{ type: "text", text: "Error: ask requires interactive (TUI) mode" }],
					details: { question: params.question, options: simpleOptions, answer: null, multi } as AskDetails,
				};
			}

			if (params.options.length === 0) {
				return {
					content: [{ type: "text", text: "Error: no options provided" }],
					details: { question: params.question, options: [], answer: null, multi } as AskDetails,
				};
			}

			const baseOptions: OptionWithDesc[] = params.options;
			const hasOther = allowCustom;
			const totalSlots = baseOptions.length + (hasOther ? 1 : 0);

			type Answer = { selected: string[]; custom?: string };
			const result = await ctx.ui.custom<Answer | null>((tui, theme, _kb, done) => {
				let optionIndex = 0;
				const checked: boolean[] = baseOptions.map(() => false);
				let editMode = false;
				let cachedLines: string[] | undefined;

				const editorTheme: EditorTheme = {
					borderColor: (s) => theme.fg("accent", s),
					selectList: {
						selectedPrefix: (t) => theme.fg("accent", t),
						selectedText: (t) => theme.fg("accent", t),
						description: (t) => theme.fg("muted", t),
						scrollInfo: (t) => theme.fg("dim", t),
						noMatch: (t) => theme.fg("warning", t),
					},
				};
				const editor = new Editor(tui, editorTheme);

				editor.onSubmit = (value) => {
					const trimmed = value.trim();
					if (trimmed) {
						done({
							selected: multi ? baseOptions.filter((_, i) => checked[i]).map((o) => o.label) : [],
							custom: trimmed,
						});
					} else {
						editMode = false;
						editor.setText("");
						refresh();
					}
				};

				function refresh() {
					cachedLines = undefined;
					tui.requestRender();
				}

				const onOther = () => optionIndex === totalSlots - 1;

				function handleInput(data: string) {
					if (editMode) {
						if (matchesKey(data, Key.escape)) {
							editMode = false;
							editor.setText("");
							refresh();
							return;
						}
						editor.handleInput(data);
						refresh();
						return;
					}

					if (matchesKey(data, Key.up)) {
						optionIndex = Math.max(0, optionIndex - 1);
						refresh();
						return;
					}
					if (matchesKey(data, Key.down)) {
						optionIndex = Math.min(totalSlots - 1, optionIndex + 1);
						refresh();
						return;
					}

					// Space toggles a checkbox in multi-select mode.
					if (multi && matchesKey(data, Key.space)) {
						if (!onOther()) {
							checked[optionIndex] = !checked[optionIndex];
							refresh();
						}
						return;
					}

					if (matchesKey(data, Key.enter)) {
						if (onOther()) {
							editMode = true;
							refresh();
						} else if (multi) {
							done({
								selected: baseOptions.filter((_, i) => checked[i]).map((o) => o.label),
							});
						} else {
							done({ selected: [baseOptions[optionIndex].label] });
						}
						return;
					}

					if (matchesKey(data, Key.escape)) {
						done(null);
					}
				}

				function render(width: number): string[] {
					if (cachedLines) return cachedLines;

					const lines: string[] = [];
					const renderWidth = Math.max(1, width);

					function addWrapped(text: string) {
						lines.push(...wrapTextWithAnsi(text, renderWidth));
					}
					function addWrappedWithPrefix(prefix: string, text: string) {
						const prefixWidth = visibleWidth(prefix);
						if (prefixWidth >= renderWidth) {
							addWrapped(prefix + text);
							return;
						}
						const wrapped = wrapTextWithAnsi(text, renderWidth - prefixWidth);
						const continuationPrefix = " ".repeat(prefixWidth);
						for (let i = 0; i < wrapped.length; i++) {
							lines.push(`${i === 0 ? prefix : continuationPrefix}${wrapped[i]}`);
						}
					}

					lines.push(theme.fg("accent", "─".repeat(renderWidth)));
					addWrappedWithPrefix(" ", theme.fg("text", params.question));
					lines.push("");

					for (let i = 0; i < totalSlots; i++) {
						const isOther = i === totalSlots - 1;
						const selected = i === optionIndex;
						const isChecked = multi && !isOther && checked[i];

						let prefix: string;
						let label: string;
						let color: "accent" | "text";

						if (isOther) {
							prefix = selected ? theme.fg("accent", "> ") : "  ";
							label = `Type something…${editMode ? " ✎" : ""}`;
							color = selected || editMode ? "accent" : "text";
						} else if (multi) {
							const box = isChecked ? theme.fg("accent", "[x] ") : "[ ] ";
							const cursor = selected ? theme.fg("accent", ">") : " ";
							prefix = `${cursor} ${box}`;
							label = `${i + 1}. ${baseOptions[i].label}`;
							color = selected || isChecked ? "accent" : "text";
						} else {
							prefix = selected ? theme.fg("accent", "> ") : "  ";
							label = `${i + 1}. ${baseOptions[i].label}`;
							color = selected ? "accent" : "text";
						}

						addWrappedWithPrefix(prefix, theme.fg(color, label));

						if (!isOther && baseOptions[i].description) {
							addWrappedWithPrefix("     ", theme.fg("muted", baseOptions[i].description!));
						}
					}

					if (editMode) {
						lines.push("");
						addWrappedWithPrefix(" ", theme.fg("muted", "Your answer:"));
						for (const line of editor.render(Math.max(1, renderWidth - 2))) {
							lines.push(` ${line}`);
						}
					}

					lines.push("");
					if (editMode) {
						addWrappedWithPrefix(" ", theme.fg("dim", "Enter to submit • Esc to go back"));
					} else if (multi) {
						addWrappedWithPrefix(
							" ",
							theme.fg("dim", "↑↓ navigate • Space toggle • Enter confirm • Esc cancel"),
						);
					} else {
						addWrappedWithPrefix(" ", theme.fg("dim", "↑↓ navigate • Enter select • Esc cancel"));
					}
					lines.push(theme.fg("accent", "─".repeat(renderWidth)));

					cachedLines = lines;
					return lines;
				}

				return {
					render,
					invalidate: () => {
						cachedLines = undefined;
					},
					handleInput,
				};
			});

			if (!result) {
				return {
					content: [{ type: "text", text: "User cancelled the question" }],
					details: { question: params.question, options: simpleOptions, answer: null, multi } as AskDetails,
				};
			}

			const details: AskDetails = {
				question: params.question,
				options: simpleOptions,
				answer: result.selected,
				wasCustom: !!result.custom,
				customText: result.custom,
				multi,
			};

			if (result.custom && result.selected.length === 0) {
				return {
					content: [{ type: "text", text: `User wrote: ${result.custom}` }],
					details,
				};
			}
			const numbered = result.selected
				.map((s) => `${simpleOptions.indexOf(s) + 1}. ${s}`)
				.join(", ");
			const tail = result.custom ? ` — User also wrote: ${result.custom}` : "";
			return {
				content: [{ type: "text", text: `User selected: ${numbered}${tail}` }],
				details,
			};
		},

		renderCall(args, theme, _context) {
			let text = theme.fg("toolTitle", theme.bold("ask ")) + theme.fg("muted", args.question);
			const opts = Array.isArray(args.options) ? args.options : [];
			if (opts.length) {
				const numbered = opts.map((o: OptionWithDesc, i: number) => `${i + 1}. ${o.label}`);
				const mode = args.multiSelect ? " (multi)" : "";
				text += `\n${theme.fg("dim", `  ${mode} Options: ${numbered.join(", ")}`)}`;
			}
			return new Text(text, 0, 0);
		},

		renderResult(result, _options, theme, _context) {
			const details = result.details as AskDetails | undefined;
			if (!details) {
				const t = result.content[0];
				return new Text(t?.type === "text" ? t.text : "", 0, 0);
			}
			if (details.answer === null) {
				return new Text(theme.fg("warning", "Cancelled"), 0, 0);
			}
			if (details.wasCustom && (!Array.isArray(details.answer) || details.answer.length === 0)) {
				return new Text(
					theme.fg("success", "✓ ") + theme.fg("muted", "(wrote) ") + theme.fg("accent", details.customText ?? ""),
					0,
					0,
				);
			}
			const labels = Array.isArray(details.answer) ? details.answer : [details.answer as string];
			const numbered = labels.map((s) => `${details.options.indexOf(s) + 1}. ${s}`).join(", ");
			const tail = details.customText ? theme.fg("muted", ` + "${details.customText}"`) : "";
			return new Text(theme.fg("success", "✓ ") + theme.fg("accent", numbered) + tail, 0, 0);
		},
	});
}
