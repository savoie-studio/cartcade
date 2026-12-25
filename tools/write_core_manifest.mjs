// write_core_manifest.mjs: writes player/js/cores.js, what the player needs
// to know about each built core before a game is loaded (whether it takes a
// BIOS, its buttons and ports), so the page doesn't have to start every
// core to find out. build.sh runs it after building the cores.
//
// Usage (from MULTI_EMU): node tools/write_core_manifest.mjs
import { readFileSync, readdirSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const player = join(root, 'player');
// The player's own loader is used, with files in place of the network.
globalThis.fetch = async url =>
  new Response(readFileSync(join(player, url)),
    { headers: { 'Content-Type': 'application/wasm' } });
const { Core } = await import(join(player, 'js', 'core.js'));

const info = {};
for (const file of readdirSync(join(player, 'cores')).filter(f => f.endsWith('.wasm')).sort()) {
  const url = `cores/${file}`;
  const core = await Core.create(url);
  const i = core.info;
  info[url] = { system_id: i.system_id, core_version: i.core_version, bios: i.bios,
                buttons: i.buttons, ports: i.ports, channels: core.channels };
}

const text = `// cores.js: written by tools/write_core_manifest.mjs from the built cores
// (build.sh runs it). Don't edit by hand.
// Core URL -> what the player needs before a game is loaded.
export const CORE_INFO = ${JSON.stringify(info, null, 2)};
`;
writeFileSync(join(player, 'js', 'cores.js'), text);
console.log(`Wrote player/js/cores.js (${Object.keys(info).join(', ')})`);
