// tests/leafos-workflow-retired.test.mjs — no workflow may invoke the retired
// C wasm rebuild, and no node-suite lane may require a wasm32 clang probe.
//
// Why this is a flat row: `tests/release/release-parity.test.mjs` only reads
// release.yml, and it is not in the `tests/*.test.mjs` glob. A stale clang
// probe in gates.yml or a stale build-script path in wasm-artifact.yml used to
// pass every gate until a runner failed on a missing compiler. This row reads
// the COMMANDS of EVERY workflow, not their step headings or their obituaries:
// a prose mention of the retired lane is fine, an invocation is not.
//
// Absence alone is not a proof, so each lane's live check is asserted too: the
// host gate, the pinned-artefact row and the asc guest build must still be
// there. Dropping a row to make this test pass is a failure.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
const workflowsDir = join(root, '.github', 'workflows');
const files = readdirSync(workflowsDir).filter((name) => name.endsWith('.yml')).sort();
const sourceOf = (name) => readFileSync(join(workflowsDir, name), 'utf8');

/* The `run:` blocks as shell commands. Deliberately small, and deliberately
 * strict: an unreadable shape is a FAILURE, never an empty scan that passes.
 * Full-line comments are stripped because the workflows legitimately name the
 * retired scripts while explaining why they are gone. */
function commandsOf(source) {
	const lines = source.split('\n');
	const bodies = [];
	for (let i = 0; i < lines.length; i += 1) {
		const m = /^(\s*)(?:-\s+)?run:\s*(.*)$/.exec(lines[i]);
		if (!m) continue;
		const indent = m[1].length;
		const rest = m[2].trim();
		if (rest && !/^[|>][-+]?$/.test(rest)) {
			bodies.push(rest);
			continue;
		}
		const body = [];
		let j = i + 1;
		for (; j < lines.length; j += 1) {
			const line = lines[j];
			if (line.trim() === '') {
				body.push('');
				continue;
			}
			if (line.length - line.trimStart().length <= indent) break;
			body.push(line);
		}
		bodies.push(body.join('\n'));
		i = j - 1;
	}
	assert.ok(bodies.length > 0, 'no run: blocks were parsed — the reader is broken, not the workflows');
	return bodies.join('\n').split('\n')
		.filter((line) => !/^\s*#/.test(line))
		.join('\n');
}

test('every workflow was read', () => {
	assert.ok(files.length >= 3,
		`only ${files.length} workflow(s) found under .github/workflows — a missing lane must not pass as absence`);
	for (const name of files) assert.ok(commandsOf(sourceOf(name)).length > 0, `${name} parsed to no commands`);
});

test('no workflow invokes the retired C rebuild or its compiler setup', () => {
	// The C product sources are gone and CMakeLists.txt refuses
	// LEAFOS_CORE_WASM=ON. A build-script call, a clang capability probe or an
	// emsdk install in ANY lane is dead setup with a second chance to drift.
	const retired = /build-leafos-wasm\.mjs|LEAFOS_CORE_WASM|LEAFOS_WASM_CLANG|wasm32-clang|wasm-ld|--target=wasm32|\bemcc\b|\bemsdk\b/;
	for (const name of files) {
		const source = sourceOf(name);
		assert.doesNotMatch(commandsOf(source), retired,
			`${name} still invokes the retired C rebuild or its clang/emcc setup`);
		// Step HEADINGS are documentation, but a probe step is not: none of
		// these lanes may announce a compiler only it can supply.
		const names = source.split('\n').filter((line) => /^\s*(?:-\s+)?name:/.test(line)).join('\n');
		assert.doesNotMatch(names, /clang|emsdk|wasm32/,
			`${name} still has a compiler-probe step: ${names}`);
		assert.doesNotMatch(source, /emsdk:\s*['"]?(?:true|1)['"]?/,
			`${name} still enables emsdk for a C build nobody runs`);
	}
});

test('the node-suite lanes require no wasm32 clang, and their live rows survive', () => {
	for (const name of ['gates.yml', 'wasm-artifact.yml']) {
		const source = sourceOf(name);
		assert.doesNotMatch(source, /LEAFOS_WASM_CLANG|command -v (wasm32-)?clang|no wasm32-capable clang/,
			`${name} still exports or probes LEAFOS_WASM_CLANG for a node-suite row`);
	}
	// ABSENCE IS NOT A SHORTER GATE: these are the checks that replaced the
	// rebuild, and each must still run its live command.
	assert.match(commandsOf(sourceOf('gates.yml')), /\.\/scripts\/gate\.sh --clean-first/,
		'the host lane no longer runs the one host gate');
	assert.match(commandsOf(sourceOf('wasm-artifact.yml')),
		/node --test tests\/artifact\/leafos-wasm\.test\.mjs/,
		'the artefact lane no longer checks the pinned bytes and exports');
	assert.match(commandsOf(sourceOf('release.yml')), /node scripts\/build-creative-guest\.mjs/,
		'the release lane no longer builds the asc guest');
});
