// menu.js — the big menu: large text over the whole window, for a controller
// from the couch, a keyboard, a mouse or a finger. It has two views: 'menu',
// a list of things to do with the game, and 'games', the library in big
// tiles. What is in them comes from app.js through `hooks`:
//   title()   the heading of the menu
//   rows()    [{ label, value, run, change }]: `run` is for choosing the row,
//             `change(-1 or 1)` for going left and right through its values
//   games()   [{ id, name, note, games: [{ title, tags, thumb, art, play }] }],
//             one tab each; `note` is shown where there are none. `thumb` is
//             a picture's address, and `art` a function that promises one,
//             called once the game comes into view
//   hasGame() whether one is running, so that Back can return to it
//   closed()  called after the menu closes
const HOLD_MS = 400, REPEAT_MS = 90;     // a direction held down goes on moving
const KEYS = { ArrowUp: 'UP', ArrowDown: 'DOWN', ArrowLeft: 'LEFT', ArrowRight: 'RIGHT',
  PageUp: 'L', PageDown: 'R', Escape: 'B', Backspace: 'B' };
const HINTS = {
  menu: { pad: 'A Choose    B Back    Left and Right Change', keys: 'Enter Choose    ' +
    'Esc Back    Left and Right Change' },
  games: { pad: 'A Play    B Back    L and R Other games    Y Go to a letter',
    keys: 'Enter Play    Esc Back    Page Up and Down Other games    A to Z Go to a letter' },
};

// Fingers need no hints.
for (const view of Object.values(HINTS)) view.touch = '';

// An element with a class, text and children.
function make(tag, className, ...children) {
  const el = document.createElement(tag);
  el.className = className;
  el.append(...children);
  return el;
}

export class BigMenu {
  constructor(root, hooks) {
    this.root = root;
    this.hooks = hooks;
    this.view = null;                    // 'menu', 'games' or null when closed
    this.tab = '';
    this.places = {};                    // the game last looked at in each tab
    this.device = 'keys';                // what was used last, for the hints
    this.next = new Map();               // controller button held -> when it repeats
    window.addEventListener('pointerdown', ev => {
      this.#useDevice(ev.pointerType === 'touch' ? 'touch' : 'keys');
    }, { capture: true });
    root.addEventListener('focusin', ev => this.#mark(ev.target));
    window.addEventListener('keydown', ev => this.#keydown(ev), { capture: true });
  }

  open(view) {
    if (!this.view) this.next = null;    // buttons already held don't count
    this.view = view;
    this.root.hidden = false;
    this.root.className = view;
    if (view === 'menu') this.#drawMenu(0); else this.#drawGames();
  }

  close() {
    if (!this.view) return;
    this.view = null;
    this.root.hidden = true;
    this.root.replaceChildren();
    this.hooks.closed();
  }

  // Draws the menu again, after something it shows has changed.
  refresh() {
    if (this.view === 'menu') this.#drawMenu(Math.max(0, this.#items().indexOf(this.#current())));
  }

  // Reads the controllers' buttons, by name; called once each screen refresh.
  poll(held, now) {
    this.next ??= new Map([...held].map(name => [name, Infinity]));
    for (const name of this.next.keys()) if (!held.has(name)) this.next.delete(name);
    for (const name of held) {
      const due = this.next.get(name);
      if (due !== undefined && now < due) continue;
      const turns = ['UP', 'DOWN', 'LEFT', 'RIGHT'].includes(name);
      this.next.set(name, !turns ? Infinity : now + (due === undefined ? HOLD_MS : REPEAT_MS));
      this.#useDevice('pad');
      this.#press(name);
      if (!this.view || !this.next) return;
    }
  }

  // The keys the menu uses don't go further, so they press nothing in a game.
  #keydown(ev) {
    if (!this.view || ev.ctrlKey || ev.metaKey || ev.altKey) return;
    let name = KEYS[ev.code];
    if (!name && this.view === 'games' && /^[a-z0-9]$/i.test(ev.key)) name = 'letter';
    if (!name) return;
    ev.preventDefault();
    ev.stopPropagation();
    this.#useDevice('keys');
    if (name === 'letter') this.#goTo(ev.key.toUpperCase()); else this.#press(name);
  }

  #useDevice(device) {
    if (this.device === device) return;
    this.device = device;
    const hint = this.root.querySelector('.menu-hint');
    if (this.view && hint) hint.textContent = HINTS[this.view][device];
  }

  #items() { return [...this.root.querySelectorAll('.menu-item')]; }
  #current() { return this.root.contains(document.activeElement) ? document.activeElement : null; }

  #press(name) {
    const at = this.#current(), letters = this.root.querySelector('.menu-letters');
    if (name === 'A' || name === 'START') { (at ?? this.#items()[0])?.click(); return; }
    if (letters && !letters.hidden) { this.#pressLetters(name, letters, at); return; }
    if (name === 'B') { this.#back(); return; }
    if (this.view === 'menu') {
      if (name === 'LEFT' || name === 'RIGHT') at?.change?.(name === 'LEFT' ? -1 : 1);
      else if (name === 'UP' || name === 'DOWN') this.#step(name === 'UP' ? -1 : 1, true);
      return;
    }
    if (name === 'L' || name === 'R') this.#otherTab(name === 'L' ? -1 : 1);
    else if (name === 'Y') this.#showLetters(true);
    else if (name === 'LEFT' || name === 'RIGHT') this.#step(name === 'LEFT' ? -1 : 1);
    else if (name === 'UP') this.#step(-this.#across());
    else if (name === 'DOWN') this.#step(this.#across());
  }

  // Moves on by `by` items. `around`: past the end is the start again.
  #step(by, around = false) {
    const items = this.#items(), at = items.indexOf(this.#current());
    if (!items.length) return;
    let to = at < 0 ? 0 : at + by;
    if (around) to = (to + items.length) % items.length;
    if (to >= items.length && Math.abs(by) > 1) {
      // Down from above a gap in the last line goes to the last game.
      const last = items.length - 1;
      if (Math.floor(at / by) < Math.floor(last / by)) to = last;
    }
    if (items[to]) this.#focus(items[to]);
  }

  // Shows where one is, also while the window itself isn't in front.
  #mark(el) {
    for (const old of this.root.querySelectorAll('.here')) old.classList.remove('here');
    el.classList.add('here');
    const i = this.view === 'games' ? this.#items().indexOf(el) : -1;
    if (i >= 0) this.places[this.tab] = i;
  }

  #focus(el) {
    el.focus({ preventScroll: true });
    this.#mark(el);
    el.scrollIntoView({ block: 'nearest' });
  }

  // How many games are side by side.
  #across() {
    const items = this.#items(), top = items[0]?.offsetTop;
    const n = items.findIndex(el => el.offsetTop !== top);
    return n < 0 ? Math.max(1, items.length) : n;
  }

  #back() {
    if (this.view === 'games') this.open('menu');
    else if (this.hooks.hasGame()) this.close();
    else this.open('games');
  }

  #hint() { return make('p', 'menu-hint', HINTS[this.view][this.device]); }

  #drawMenu(at) {
    const rows = this.hooks.rows().map(({ label, value, run, change }) => {
      const b = make('button', 'menu-item', make('span', '', label));
      if (value !== undefined) b.append(make('span', 'menu-value', value));
      b.change = change && (by => { change(by); this.refresh(); });
      b.onclick = () => {
        if (!run) { b.change(1); return; }
        run();
        this.refresh();
      };
      return b;
    });
    const list = make('div', 'menu-list', ...rows);
    this.root.replaceChildren(make('div', 'menu-side', make('h2', '', this.hooks.title()), list,
      this.#hint()));
    // A click beside the menu goes back to the game.
    this.root.onclick = ev => { if (ev.target === this.root) this.#back(); };
    if (rows.length) this.#focus(rows[Math.min(at, rows.length - 1)]);
  }

  #drawGames() {
    this.root.onclick = null;
    this.tabs = this.hooks.games();
    if (!this.tabs.some(t => t.id === this.tab))
      this.tab = (this.tabs.find(t => t.games.length) ?? this.tabs[0]).id;
    const bar = make('div', 'menu-tabs', ...this.tabs.map(t => {
      const b = make('button', '', t.name);
      b.setAttribute('aria-pressed', String(t.id === this.tab));
      b.onclick = () => { this.tab = t.id; this.#drawGames(); };
      return b;
    }));
    const back = make('button', 'menu-back', 'Menu');
    back.onclick = () => this.open('menu');
    bar.append(back);
    const { games, note } = this.tabs.find(t => t.id === this.tab);
    const pictures = games.some(g => g.thumb || g.art);
    this.arrivals?.disconnect();
    const list = make('div', `menu-games${games.some(g => g.thumb) ? '' : ' covers'}`,
      ...games.map(g => {
        const b = make('button', 'menu-item');
        if (pictures) b.append(this.#picture(g));
        b.append(make('span', '', g.title), make('span', 'menu-value', g.tags));
        b.onclick = () => g.play();
        return b;
      }));
    if (!games.length) list.append(make('p', 'menu-note', note));
    const letters = make('div', 'menu-letters');
    letters.hidden = true;
    this.root.replaceChildren(bar, letters, list, this.#hint());
    this.#awaitArt(list);
    bar.querySelector('[aria-pressed="true"]')?.scrollIntoView({ inline: 'nearest' });
    const items = this.#items();
    this.#focus(items[Math.min(this.places[this.tab] ?? 0, items.length - 1)] ?? back);
  }

  // A game's picture, with its title there until there is one.
  #picture({ title, thumb, art }) {
    const box = make('span', 'menu-picture');
    const image = url => {
      const img = make('img', '');
      img.alt = '';
      img.decoding = 'sync';
      img.src = url;
      return img;
    };
    // Box art is shown once it is ready to draw; a damaged file leaves the title.
    const show = async url => {
      if (!url) return;
      const img = image(url);
      try { await img.decode(); } catch { return; }
      box.replaceChildren(img);
    };
    if (thumb) box.append(image(thumb)); else box.append(title);
    if (!thumb && art) box.load = () => art().then(show);
    return box;
  }

  // Box art is read as it comes into view.
  #awaitArt(list) {
    this.arrivals = new IntersectionObserver(entries => {
      for (const { target, isIntersecting } of entries) if (isIntersecting) {
        this.arrivals.unobserve(target);
        target.load();
      }
    }, { root: list, rootMargin: '100% 0px' });
    for (const box of list.querySelectorAll('.menu-picture'))
      if (box.load) this.arrivals.observe(box);
  }

  #otherTab(by) {
    const n = this.tabs.length, at = this.tabs.findIndex(t => t.id === this.tab);
    this.tab = this.tabs[(at + by + n) % n].id;
    this.#drawGames();
  }

  // ---- going to a letter ----

  #games() { return this.tabs.find(t => t.id === this.tab).games; }

  // The letter a game is under; digits and signs are together under #.
  #letterOf(game) {
    const c = game.title.normalize('NFD')[0]?.toUpperCase() ?? '#';
    return /[A-Z]/.test(c) ? c : '#';
  }

  #goTo(letter) {
    if (!/[A-Z]/.test(letter)) letter = '#';
    const i = this.#games().findIndex(g => this.#letterOf(g) === letter);
    this.#showLetters(false);
    if (i >= 0) this.#focus(this.#items()[i]);
  }

  // The row of letters, for a controller, starting at the game now chosen.
  #showLetters(on) {
    const box = this.root.querySelector('.menu-letters');
    if (!on) { box.hidden = true; return; }
    if (!this.#games().length) return;
    const here = this.#letterOf(this.#games()[this.places[this.tab] ?? 0]);
    box.replaceChildren(...[...new Set(this.#games().map(g => this.#letterOf(g)))].map(letter => {
      const b = make('button', '', letter);
      b.onclick = () => this.#goTo(letter);
      return b;
    }));
    box.hidden = false;
    this.#focus([...box.children].find(b => b.textContent === here));
  }

  #pressLetters(name, box, at) {
    const all = [...box.children], i = all.indexOf(at);
    if (name === 'LEFT' || name === 'RIGHT')
      this.#focus(all[(i + (name === 'LEFT' ? -1 : 1) + all.length) % all.length]);
    else if (name === 'B' || name === 'Y' || name === 'DOWN') {
      this.#showLetters(false);
      this.#focus(this.#items()[this.places[this.tab] ?? 0]);
    }
  }
}
