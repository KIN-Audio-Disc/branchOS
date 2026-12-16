/* as-nav-action-probe.ts — the AS half of the nonzero-@action parity test.
 *
 * It lives outside src/entry.ts so the shipped module's import set is untouched.
 * The host copies the CORE|HOST lanes into these bytes, the SHIPPED NavResolver
 * reads field 23, and the exports answer the id and the name it consumed. */
import * as sk from "../../src/generated/sketch.generated";
import {
  STATE_LANE_CORE, STATE_LANE_HOST
} from "../../src/generated/state.generated";
import { NavDecision, NavResolver } from "../../src/nav";

const bytes = new Uint8Array(384);
const resolver = new NavResolver();
let decision: NavDecision = new NavDecision();
let len: i32 = 0;

export function read(): i32 {
  len = sk.stateReadLane(<i32>bytes.dataStart, bytes.length,
                         STATE_LANE_CORE | STATE_LANE_HOST);
  return len;
}
export function resolve(): void { decision = resolver.resolve(bytes, len); }
export function action(): i32 { return decision.action; }
export function target(): i32 { return decision.target; }
export function seen(): i32 { return decision.seen ? 1 : 0; }
export function nameLen(): i32 { return decision.actionName.length; }
export function nameCode(at: i32): i32 {
  return decision.actionName.charCodeAt(at);
}
