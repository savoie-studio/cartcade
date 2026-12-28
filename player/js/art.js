// art.js — box art: which picture belongs to which game. The pictures are the
// user's own files, in a folder called boxart beside the games, each with its
// game's file name:
//   snes/F-Zero (USA).sfc  has  snes/boxart/F-Zero (USA).png
// Only that name counts. A picture of nearly the same name may be of another
// region's box or another game, so such a game shows its title instead.

export const ART_FOLDER = 'boxart';
const PICTURE = /\.(png|jpe?g|webp)$/i;

// Whether a path is inside such a folder, where no games are looked for.
export function inArtFolder(path) {
  return path.toLowerCase().split('/').slice(0, -1).includes(ART_FOLDER);
}

export const isPicture = name => PICTURE.test(name) && !name.startsWith('.');

// A path without its extension, for comparing: the same letter can be stored
// in two ways (é as one character, or as e and an accent), and some systems
// tell capitals apart while others don't.
const plain = path => path.replace(/\.[^./]+$/, '').normalize('NFC').toLowerCase();

// The pictures of a library folder, for findPicture. paths: all of its files'.
export function artIndex(paths) {
  return new Map(paths.map(path => [plain(path), path]));
}

// The path of a game's picture, or undefined. Collections of box art write _
// for the characters some systems don't allow in a file's name.
export function findPicture(index, gamePath) {
  const cut = gamePath.lastIndexOf('/') + 1;
  const dir = `${gamePath.slice(0, cut)}${ART_FOLDER}/`, name = gamePath.slice(cut);
  return index.get(plain(dir + name)) ??
    index.get(plain(dir + name.replace(/[&*:`<>?\\|"]/g, '_')));
}
