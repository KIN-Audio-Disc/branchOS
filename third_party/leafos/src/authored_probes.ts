/* authored_probes.ts — ONE scalar export surface for the typed authored store.
 *
 * This is a façade, not a model: world_author.ts owns the store, its wire
 * codec and the ONE adoptLanes fill method, and the generated worldAuthored
 * door publishes that store's own bytes. Hosts and the byte-proof test compile
 * this file so neither has to name a lane accessor, a default or a fill point.
 */
export * from "./world_author";

import { authoredWorld } from "./world_author";

/* Host-lane probes: the SAME store, not a second World-view copy. */
export function authoredHostCover(): i32 { return authoredWorld().hostCover; }
export function authoredHostLayers(): i32 { return <i32>authoredWorld().hostLayers; }
export function authoredHostBg(): i32 { return <i32>authoredWorld().hostBg; }
