// write_state_layout.mjs — writes cores/<core>/state_layout.c: the name,
// type and place of every value in the core's save states, as the compiler
// lays them out. States carry this list, so a later core can find each value
// by name (see "Save states" in docs/CORE_INTERFACE.md). build.sh runs it
// before compiling a core.
//
// Usage: node tools/write_state_layout.mjs <core folder> <source> <wasm target> <tag=struct>...
//   A tag is a state chunk ("GBA" stands for "GBA "), and the struct is what
//   the chunk holds.
//   --freeze  also writes state_layout_base.txt, the list used for states
//             from before states carried their own. It describes states that
//             already exist, so it is written once and never again.
import { spawnSync } from 'node:child_process';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const args = process.argv.slice(2);
const freeze = args.includes('--freeze');
const [dir, source, target, ...wanted] = args.filter(a => a !== '--freeze');
const fail = why => { console.error(`error: state layout of ${dir}: ${why}`); process.exit(1); };

// Clang's own report of where it puts everything in each struct.
const py = join(root, '.tools/venv/bin/python');
const lib = spawnSync(py, ['-c', 'import ziglang,os;print(os.path.dirname(ziglang.__file__))'],
    { encoding: 'utf8' }).stdout.trim();
const include = ['include', 'libc/include/wasm-wasi-musl',
  'libc/include/generic-musl'].flatMap(d => ['-isystem', join(lib, 'lib', d)]);
const r = spawnSync(py, ['-m', 'ziglang', 'clang', '-target', target, '-std=c11', '-w',
  '-fsyntax-only', ...include,
  '-Xclang', '-fdump-record-layouts-complete', '-Xclang', '-fdump-record-layouts-canonical',
    join(dir, source)], { encoding: 'utf8', maxBuffer: 1 << 28 });
if (r.status) fail(r.stderr || r.error);

// The report: struct name -> { size, fields: [{ offset, type, name }] }.
const records = new Map();
for (const block of r.stdout.split('*** Dumping AST Record Layout').slice(1)) {
  const lines = block.split('\n').map(l => /^\s*(\d+)?\s*\|( *)(.*)$/.exec(l)).filter(Boolean);
  const size = +/sizeof=(\d+)/.exec(block)?.[1];
  const fields = lines.slice(1).filter(m => m[1] !== undefined && m[2].length === 3)
    .map(m => {
      const at = m[3].lastIndexOf(' ');
      return { offset: +m[1], type: m[3].slice(0, at), name: m[3].slice(at + 1) };
    });
  // An unnamed struct is known by where it was declared.
  records.set(lines[0][3].replace(/^(struct|union) /, '').replace(/^.*::(?=\(unnamed at)/, ''),
    { size, fields });
}

// The compiler's names for plain types, as the layout writes them.
const PLAIN = { float: 'f4', double: 'f8', 'long long': 's8', 'unsigned long long': 'u8',
  long: 's4', 'unsigned long': 'u4',
  'unsigned char': 'u1', 'signed char': 's1', char: 's1', short: 's2', 'unsigned short': 'u2',
    int: 's4', 'unsigned int': 'u4' };
// saved pointers are numbers
const plain = t => PLAIN[t] ?? (/\*$|^enum /.test(t) ? 'u4' : null);

// Lists a struct's values, going into the structs inside it. Lists of plain
// values stay one line ("u2*8"); each struct in a list has lines of its own.
function list(record, at, prefix, out) {
  for (const f of record.fields) {
    if (/:/.test(f.type) && !/unnamed at/.test(f.type)) fail(`${prefix}${f.name} is a bit field`);
    const m = /^(.*?)((?:\[\d+\])*)$/.exec(f.type), type = m[1].replace(/^(const|volatile) /, '');
    const dims = [...m[2].matchAll(/\d+/g)].map(Number), count = dims.reduce((a, b) => a * b, 1);
    const kind = plain(type);
    if (kind) {
      out.push([kind + (dims.length ? `*${count}` : ''), at + f.offset, prefix + f.name]);
      continue;
    }
    const inner = records.get(type.replace(/^(struct|union) /, '')
      .replace(/^.*::(?=\(unnamed at)/, ''));
    if (!inner) fail(`unknown type "${type}" of ${prefix}${f.name}`);
    for (let i = 0; i < count; i++)
      list(inner, at + f.offset + i * inner.size,
        `${prefix}${f.name}${dims.length ? `[${i}]` : ''}.`, out);
  }
  return out;
}

// One layout for each tag asked for: its size, then its values.
const layouts = wanted.map(w => {
  const [tag, struct] = w.split('=');
  const record = records.get(struct);
  if (!record) fail(`no struct ${struct}`);
  const fields = list(record, 0, '', []);
  if (new Set(fields.map(f => f[2])).size !== fields.length)
    fail(`${struct} has two values of one name`);
  return { tag: tag.padEnd(4),
    text: `${record.size}\n${fields.map(f => f.join(' ')).join('\n')}\n` };
});

// The fixed base list, and the values that have been renamed since.
const basePath = join(dir, 'state_layout_base.txt');
if (freeze) {
  if (existsSync(basePath)) fail('state_layout_base.txt exists already; it must not change');
  const version = +/#define \w*STATE_VERSION (\d+)/.exec(readFileSync(join(dir, source),
    'utf8'))[1];
  writeFileSync(basePath, `version ${version}\n` + layouts.map(l => `[${l.tag}]\n${l.text}`)
    .join(''));
}
const baseText = readFileSync(basePath, 'utf8');
const base = new Map([...baseText.matchAll(/^\[(.{4})\]\n([^[]*(?:\[\d[^[]*)*)/gm)].map(m =>
  [m[1], m[2]]));
const renamesPath = join(dir, 'state_renames.txt');
const renames = !existsSync(renamesPath) ? '' : readFileSync(renamesPath, 'utf8').split('\n')
  .map(l => l.replace(/#.*/, '').trim())
  .filter(Boolean).map(l => l.split(/\s+/).join(' ') + '\n').join('');

// The C file. It is only written when it changes, so builds stay quick.
const c = text => text.split('\n').slice(0, -1).map(l => `    "${l}\\n"`).join('\n') || '    ""';
const id = tag => tag.trim().toLowerCase();
let out = `/* Written by tools/write_state_layout.mjs from the saved structs. Don't edit. ` +
  `*/\n#include "../common/emu_common.h"\n\n`;
for (const { tag, text } of layouts) {
  out += `static const char ${id(tag)}_now[] =\n${c(text)};\n`;
  if (base.has(tag) && base.get(tag) !== text)
    out += `static const char ${id(tag)}_base[] =\n${c(base.get(tag))};\n`;
}
out += `\nconst EmuLayout emu_layouts[] = {\n` + layouts.map(({ tag, text }) =>
  `    {"${tag}", ${id(tag)}_now, ` +
    `${!base.has(tag) ? '0' : base.get(tag) === text ? `${id(tag)}_now` : `${id(tag)}_base`}},\n`)
    .join('') + `    {"", 0, 0},\n};\n`;
out += `const u32 emu_layout_base_version = ${+/^version (\d+)/.exec(baseText)[1]};\nconst char ` +
  `emu_layout_renames[] =\n${c(renames)};\n`;
const path = join(dir, 'state_layout.c');
if (!existsSync(path) || readFileSync(path, 'utf8') !== out) writeFileSync(path, out);
