/* authored_probes.ts — ONE scalar export surface for the typed authored store.
 *
 * This is a façade, not a model: world_author.ts owns the store and its wire
 * codec; core_lane_adapter.ts owns the temporary C-lane bridge. Hosts and the
 * byte-proof test compile this file so neither has to know which of the two
 * owns a given probe. Delete this file's three adapter re-exports when the
 * ABI bump removes core_lane_adapter.ts.
 */
export * from "./world_author";

import { lanePtr, laneCap, adoptScratch, adoptHostScratch } from "./core_lane_adapter";
import { authoredWorld } from "./world_author";

export function authoredLanePtr(): i32 { return lanePtr(); }
export function authoredLaneCap(): i32 { return laneCap(); }
export function authoredFromCore(len: i32): bool { return adoptScratch(len); }
export function authoredFromHost(len: i32): bool { return adoptHostScratch(len); }

/* Host-lane probes: the SAME store, not a second World-view copy. */
export function authoredHostCover(): i32 { return authoredWorld().hostCover; }
export function authoredHostLayers(): i32 { return <i32>authoredWorld().hostLayers; }
export function authoredHostBg(): i32 { return <i32>authoredWorld().hostBg; }
