/* pages.ts — the six named sketches, one per LK_SCREEN_* id.
 *
 * The order IS the ABI: leafos_core.h LK_SCREEN_HOME..SETTINGS is 0..5. The
 * router indexes this array; it never switches on a page name. Adding a page
 * means adding a file under pages/, importing it here and extending the core
 * enum in the same change. There are no capture structs and no per-page
 * binaries: each class is a p5-shaped draw(g, world, tick).
 */
import { SketchPage } from "./pages/interface";
import { HomePage } from "./pages/home";
import { BrowsePage } from "./pages/browse";
import { PlayingPage } from "./pages/playing";
import { PlaylistPage } from "./pages/playlist";
import { HistoryPage } from "./pages/history";
import { SettingsPage } from "./pages/settings";

export const PAGES: SketchPage[] = [
  new HomePage(),
  new BrowsePage(),
  new PlayingPage(),
  new PlaylistPage(),
  new HistoryPage(),
  new SettingsPage()
];

export const PAGE_COUNT: i32 = PAGES.length;
