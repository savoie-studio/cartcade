// version.mjs — checks that the player and the single file show the version
// at the top of CHANGELOG.md: "1.2 (unreleased)" while it is being made, and
// "1.2" once its line has a date. The number must follow the version before
// it: 1.1 is followed by 1.1.1, 1.2 or 2.0.
//
// Usage: node tests/version.mjs
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';

const read = path => readFileSync(new URL(`../${path}`, import.meta.url), 'utf8');

// The versions with their numbers, newest first.
const versions = [...read('CHANGELOG.md').matchAll(/^## (.*)$/gm)].map(([, line]) => {
  const m = /^(\d+)\.(\d+)(?:\.(\d+))? \((unreleased|\d{1,2} [A-Z][a-z]+ \d{4})\)$/.exec(line);
  assert(m, `changelog heading "${line}": expected a version and its date, or (unreleased)`);
  return { numbers: [+m[1], +m[2], +(m[3] ?? 0)], date: m[4],
    text: line.replace(/ \(.*/, '') };
});
const [now, last] = versions;
if (last) {
  const [a, b, c] = last.numbers;
  assert([[a, b, c + 1], [a, b + 1, 0], [a + 1, 0, 0]].some(v => v.join() === now.numbers.join()),
    `${now.text} doesn't follow ${last.text}`);
}
for (const v of versions.slice(1))
  assert.notEqual(v.date, 'unreleased', `${v.text} has no date, but isn't the newest`);

const want = now.text + (now.date === 'unreleased' ? ' (unreleased)' : '');
for (const page of ['player/index.html', 'dist/cartcade.html']) {
  if (!existsSync(new URL(`../${page}`, import.meta.url))) continue;
  const shown = /<p class="hint">Cartcade ([^<]*)<\/p>/.exec(read(page))?.[1];
  assert.equal(shown, want, `${page} shows version ${shown}, the changelog says ${want}`);
}
console.log(`version ${want}: PASS`);
