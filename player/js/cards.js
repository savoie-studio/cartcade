// cards.js — the e-Reader's cards, waiting to go through the reader.
//
// A card has one or two strips of dots along its edges, and a file (.raw)
// holds what one strip says. The core does the rest (cores/gba/gba_ereader.c):
// it draws the dots, and the e-Reader's own program reads them.
import { extensionOf } from './systems.js';
import { extract, listZip } from './rom.js';

const STRIP_SIZES = [1872, 2912];               // a short strip and a long one

export const isCard = file => extensionOf(file.name) === 'raw';

// The strips in some files, ZIPs of them included, in the order of their
// names: { name, bytes }. Card 10 comes after card 9.
export async function readCards(files) {
  const cards = [];
  for (const file of files) {
    if (isCard(file)) {
      cards.push({ name: file.name, bytes: new Uint8Array(await file.arrayBuffer()) });
    } else if (extensionOf(file.name) === 'zip') {
      const zip = new Uint8Array(await file.arrayBuffer());
      // Not macOS's ._name copies, which hold file details.
      for (const entry of listZip(zip).filter(e => isCard(e) && !/(^|\/)\._/.test(e.name)))
        cards.push({ name: entry.name.split('/').pop(), bytes: await extract(zip, entry) });
    }
  }
  const wrong = cards.find(card => !STRIP_SIZES.includes(card.bytes.length));
  if (wrong) throw new Error(`${wrong.name} isn't an e-Reader card: a strip of its dots is ` +
    `${STRIP_SIZES.join(' or ')} bytes, and this is ${wrong.bytes.length}.`);
  for (const card of cards) card.name = card.name.replace(/\.raw$/i, '');
  return cards.sort((a, b) => a.name.localeCompare(b.name, 'en', { numeric: true }));
}

// The strips to scan, one each time the game asks for a card.
export class CardStack {
  constructor() { this.replace([]); }

  // Puts these in place of the ones there.
  replace(cards) { this.cards = cards; this.choose(0); }

  // The strip with this number is the next.
  choose(next) { this.next = next; this.inside = -1; }

  // Call before each frame: `core` is the e-Reader's. Returns whether the
  // next strip has changed. One that the game gave up on, because a button
  // was pressed, is the next again.
  feed(core) {
    if (this.inside < 0 && this.next >= this.cards.length) return false;
    const { filming, busy, whole } = core.cardReader();
    if (this.inside >= 0 && !busy) {
      const again = !whole;
      this.choose(again ? this.inside : this.next);
      if (again) return true;
    }
    if (!filming || busy || this.next >= this.cards.length) return false;
    this.inside = this.next;
    core.scanCard(this.cards[this.next++].bytes);
    return true;
  }
}
