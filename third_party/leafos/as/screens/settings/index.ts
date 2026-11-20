/* screens/settings/index.ts — one folder per screen: its packed state, its
 * page draw and nothing else. The generic entry imports only this name. */
export {
  SETTINGS_MAGIC, SETTINGS_VERSION, SETTINGS_HEADER, MAX_RECORDS,
  SettingsInput, SettingsRecord,
} from "./state";
export { drawSettings } from "./page";
