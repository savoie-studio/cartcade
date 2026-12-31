// video.js — draws core frames with WebGL2, through a choice of visual
// filters. Falls back to a plain 2D canvas (no filters) without WebGL2.

export const FILTERS = {
  sharp: 'Sharp pixels',
  smooth: 'Smooth',
  scanlines: 'Scanlines',
  lcd: 'LCD grid',
  crt: 'CRT',
};

// Picture presets, for the consoles played on a television and for the
// handhelds: a filter, with a cable for the first, and whether there are LCD
// colors and ghosting for the second.
export const PRESETS = {
  tv: {
    sharp: { label: 'Sharp', filter: 'sharp', cable: 'off' },
    oldtv: { label: 'Old TV', filter: 'crt', cable: 'composite' },
    goodtv: { label: 'Good TV', filter: 'crt', cable: 'svideo' },
  },
  handheld: {
    sharp: { label: 'Sharp', filter: 'sharp', lcd: false, ghosting: false },
    handheld: { label: 'Handheld screen', filter: 'lcd', lcd: true, ghosting: true },
  },
};

// "LCD colors": how a handheld's screen showed the colors a game asks for.
// Games were drawn for those screens, whose colors were paler and less
// saturated than the raw values. Each entry mixes the raw red, green and
// blue into each shown channel; every row sums to 1, so white stays white.
export const LCD_COLORS = {
  // Not ours: a mix many emulators use, known from byuu's higan.
  gbc: [26 / 32, 4 / 32, 2 / 32,
        0 / 32, 24 / 32, 8 / 32,
        6 / 32, 4 / 32, 22 / 32],
  // Not ours: from the libretro gba-color shader by Pokefan531 and hunterk.
  gba: [0.80, 0.275, -0.075,
        0.135, 0.64, 0.225,
        0.195, 0.155, 0.65],
};
const IDENTITY = [1, 0, 0, 0, 1, 0, 0, 0, 1];

// "Brightness", 0.5 to 2 with 1 as the game made it. Up lifts dark parts most,
// while black stays black and white stays white, so bright parts keep their
// detail. Down dims everything alike, as a lamp turned down.
export const brighter = (value, by) => (by > 1 ? value ** (1 / by) : value * by);

const VERTEX = `#version 300 es
in vec2 aPos;
uniform float uDown;   // -1 on the screen, whose rows go up; 1 into a texture
out vec2 vUv;
void main() {
  vUv = vec2(aPos.x, aPos.y * uDown) * 0.5 + 0.5;
  gl_Position = vec4(aPos, 0.0, 1.0);
}`;

const HEADER = `#version 300 es
precision highp float;
in vec2 vUv;
out vec4 outColor;
uniform sampler2D uTex;
uniform vec2 uSrc;   // source size in pixels
uniform vec2 uFine;  // the texture's size: wider than the source after a cable
uniform vec2 uOut;   // output size in device pixels
uniform mat3 uColor; // LCD color correction (identity when off)
vec3 tex(vec2 uv) { return clamp(uColor * texture(uTex, uv).rgb, 0.0, 1.0); }
`;
// Around a filter: the same as `brighter`, last of all.
const BRIGHTNESS = `
uniform float uBright;
void main() {
  picture();
  if (uBright > 1.0) outColor.rgb = pow(outColor.rgb, vec3(1.0 / uBright));
  else outColor.rgb *= uBright;
}`;

// Pixels with sharp edges at any size: a dot of the screen shows the pixels
// it covers, each by its share. A dot covers at most two in each direction,
// so the texture's own blending gives that average when it is asked at the
// right spot: the nearest edge, moved by the share on either side. The aim is
// that of the "sharp bilinear" and "pixellate" shaders shared among emulators;
// this way of reaching it is our own.
const SHARP = `
vec3 sharp(vec2 uv) {
  vec2 at = uv * uFine, size = min(uFine / uOut, 1.0);
  vec2 edge = floor(at + 0.5);
  return tex((edge + clamp((at - edge) / size, -0.5, 0.5)) / uFine);
}`;

// The filters. Each one's picture() sets outColor.
const SHADERS = {
  sharp: SHARP + `
void picture() { outColor = vec4(sharp(vUv), 1.0); }`,

  // The texture's own blending, from each pixel to the next.
  smooth: `
void picture() { outColor = vec4(tex(vUv), 1.0); }`,

  // Darker between the lines, and a little brighter overall to make up for it.
  scanlines: SHARP + `
void picture() {
  vec3 c = sharp(vUv);
  float f = fract(vUv.y * uSrc.y);
  float line = 0.62 + 0.38 * sin(3.14159265 * f);
  outColor = vec4(min(c * line * 1.18, 1.0), 1.0);
}`,

  // A handheld's grid: a thin dark line around each pixel.
  lcd: SHARP + `
void picture() {
  // The Super Nintendo's and Nintendo 64's pictures come with their dots
  // doubled across: one cell for each two.
  vec2 cells = uSrc * vec2(uSrc.x > uSrc.y * 1.9 ? 0.5 : 1.0, 1.0);
  vec2 f = fract(vUv * cells);
  vec2 px = cells / uOut;                      // cells per output pixel
  vec2 edge = smoothstep(vec2(0.0), px * 1.5, f) * smoothstep(vec2(1.0), 1.0 - px * 1.5, f);
  float grid = mix(0.72, 1.0, edge.x * edge.y);
  // Brighter by the light the lines take away, 0.515 of it where they are.
  vec2 clear = max(1.0 - 1.5 * px, 0.0);
  float gain = pow(1.0 - 0.515 * (1.0 - clear.x * clear.y), -1.0 / 2.2);
  outColor = vec4(min(sharp(vUv) * grid * gain, 1.0), 1.0);
}`,

  // A tube. The beam draws each line as a soft stripe, wider where it is
  // brighter; stripes of color sit in front of it; the glass bulges a little
  // and the corners get less light. Light adds up, so the sums are done on
  // amounts of light rather than on the picture's values. The idea is that of
  // the many CRT shaders made for emulators; the code is our own.
  crt: `
vec3 light(vec2 at) { return pow(tex(at / uSrc), vec3(2.2)); }
vec3 line(float x, float y) {
  return light(vec2(x, y)) * 0.5 + (light(vec2(x - 0.6, y)) + light(vec2(x + 0.6, y))) * 0.25;
}
vec3 beam(vec3 c, float away) {
  vec3 width = 0.2 + 0.12 * sqrt(c);
  return c * exp(-0.5 * away * away / (width * width)) * 0.4 / width;
}
void picture() {
  vec2 p = vUv * 2.0 - 1.0;                    // from the middle, -1 to 1
  p += p * p.yx * p.yx * vec2(0.03, 0.04);
  vec2 inside = (1.0 - abs(p)) * uOut * 0.5;   // dots to the glass's edge
  float shown = clamp(min(inside.x, inside.y) + 0.5, 0.0, 1.0);
  vec2 at = (p * 0.5 + 0.5) * uSrc;
  float row = floor(at.y - 0.5) + 0.5, away = at.y - row;
  vec3 c = beam(line(at.x, row), away) + beam(line(at.x, row + 1.0), 1.0 - away);
  int stripe = int(gl_FragCoord.x) % 3;
  c *= vec3(stripe == 0, stripe == 1, stripe == 2) * 0.36 + 0.88;
  c *= (1.0 - 0.5 * p.x * p.x * p.y * p.y) * 1.05 * shown;
  outColor = vec4(pow(min(c, 1.0), vec3(1.0 / 2.2)), 1.0);
}`,
};

// ---- before the filter: the cable to a television, and a slow screen ----

// "TV cable". A console sent brightness (Y) and color (I, Q) as waves. The
// color rides on a carrier: in the composite cable on the same wire as the
// brightness, in S-Video on its own. The television takes them apart again,
// and can't do it perfectly: fine patterns blend, and in composite they
// also turn into color, and sharp color edges into dots.
//
// The idea of such a filter comes from Shay Green's (blargg's) NTSC filters
// and Themaister's NTSC shaders. The code is our own, from the NTSC standard
// and each console's timing.
//
// This makes that wave and takes it apart. Time is counted in turns of the
// carrier. Each result is a weighted sum of the wave at STEP points a turn,
// REACH turns to each side. Six points a turn fall evenly on the dots of the
// NES and Super Nintendo, so patterns one dot wide cancel exactly.
export const CABLES = { off: 'None (clean)', svideo: 'S-Video (soft)',
  composite: 'Composite (color fringes)' };
const STEP = 6, REACH = 2, TAPS = 2 * REACH * STEP + 1;
// How the consoles time it: turns in the picture's full width of `dots`,
// and how far the carrier moves on from line to line and picture to picture.
const TIMING = {
  nes: { dots: 256, turns: 256 * 2 / 3, line: 1 / 3, picture: 1 / 3 },
  snes: { dots: 512, turns: 256 * 2 / 3, line: 1 / 3, picture: 1 / 3 },
  n64: { dots: 640, turns: 640 * 315 / 88 / 12.1704, line: 1 / 2, picture: 1 / 2 },
};
TIMING.gb = TIMING.snes;     // the Super Game Boy
export function cableWeights() {
  const at = Array.from({ length: TAPS }, (_, i) => (i - (TAPS - 1) / 2) / STEP);
  const fade = t => 0.5 + 0.5 * Math.cos(Math.PI * t / (REACH + 1 / STEP));
  const whole = list => {
    const sum = list.reduce((a, b) => a + b);
    return list.map(v => v / sum);
  };
  const strength = (list, f) =>
    list.reduce((sum, v, i) => sum + v * Math.cos(2 * Math.PI * f * at[i]), 0);
  // Color changes slowly: a plain fade. It leaves nothing of a steady gray.
  const color = whole(at.map(t => 0.5 + 0.5 * Math.cos(Math.PI * t / REACH)));
  // Brightness up to a little past the carrier.
  const bright = whole(at.map(t =>
    (t ? Math.sin(2.2 * Math.PI * t) / (Math.PI * t) : 2.2) * fade(t)));
  // In composite, without what was taken for color.
  const wave = color.map((v, i) => v * 2 * Math.cos(2 * Math.PI * at[i]));
  const share = strength(bright, 1) / strength(wave, 1);
  return { at, color, bright, notched: bright.map((v, i) => v - wave[i] * share), strength };
}
const CABLE = `
uniform vec3 uWeights[${TAPS}];   // brightness, brightness beside color, color
uniform float uTurns;         // turns of the carrier in a source pixel
uniform vec2 uPhase;          // of the first line, and from line to line
uniform bool uOneWire;
const mat3 TO_YIQ = mat3(0.299, 0.596, 0.211, 0.587, -0.274, -0.523, 0.114, -0.322, 0.312);
const mat3 TO_RGB = mat3(1.0, 1.0, 1.0, 0.956, -0.272, -1.106, 0.619, -0.647, 1.703);
void main() {
  float x = vUv.x * uSrc.x, row = floor(vUv.y * uSrc.y);
  float phase = fract(uPhase.x + uPhase.y * row);
  ivec2 last = ivec2(uSrc) - 1;
  vec3 got = vec3(0.0);
  for (int i = 0; i < ${TAPS}; i++) {
    float there = x + float(i - ${(TAPS - 1) / 2}) / ${STEP}.0 / uTurns;
    vec3 sent = TO_YIQ * texelFetch(uTex, clamp(ivec2(floor(there), row), ivec2(0), last), 0).rgb;
    if (uOneWire) {
      float turn = 6.28318531 * fract(there * uTurns + phase);
      vec2 carrier = vec2(cos(turn), sin(turn));
      float wave = sent.x + dot(sent.yz, carrier);
      got += wave * vec3(uWeights[i].y, 2.0 * carrier * uWeights[i].z);
    } else got += sent * uWeights[i].xzz;
  }
  outColor = vec4(clamp(TO_RGB * got, 0.0, 1.0), 1.0);
}`;

// "Screen ghosting". The liquid crystals of the first handhelds took longer
// than a picture to turn, so each was seen over the one before. Half and
// half with the last picture makes things that blink every other picture
// see-through; a little of what was shown before that leaves a short trail.
// Mixed as amounts of light, as the eye does. The idea comes from Harlequin's
// Game Boy shader and others like it; the code and the shares are our own.
const GHOST = `
uniform sampler2D uBefore, uShown;
vec3 light(sampler2D t) { return pow(texelFetch(t, ivec2(vUv * uSrc), 0).rgb, vec3(2.2)); }
void main() {
  vec3 now = (light(uTex) + light(uBefore)) * 0.5;
  outColor = vec4(pow(mix(now, light(uShown), 0.2), vec3(1.0 / 2.2)), 1.0);
}`;

// ---- drawing ----

// The height for a picture of `lines` lines where `room` is free: a whole
// number of dots for each line, so that all are equally tall. With `trim`
// that may be a little more than fits, and the edges are cut: a fourteenth
// at most, 8 of 224 lines at the top and at the bottom, which televisions
// hid too. RetroArch calls this integer overscale.
export function wholeSize(room, lines, trim) {
  const up = Math.ceil(room / lines) * lines;
  if (trim && up - room <= up / 14) return up;
  return room >= lines ? Math.floor(room / lines) * lines : room;
}

export class Video {
  constructor(canvas) {
    this.canvas = canvas;
    this.filter = 'sharp';
    this.integerScale = false;
    this.trim = false;      // whole-number scaling may cut the edges (see `size`)
    this.aspect = 1;        // pixel aspect ratio of the current system
    this.lcdColors = null;  // a key of LCD_COLORS while correction is on
    this.cable = null;      // { kind: 'svideo' or 'composite', system }
    this.ghosting = false;
    this.brightness = 1;    // see `brighter`
    this.crop = null;       // { left, right, top, bottom }: source pixels not shown
    this.stretch = 1;       // how much wider than that, as a widescreen television shows it
    this.src = { width: 0, height: 0 };
    this.gl = canvas.getContext('webgl2',
      { alpha: false, antialias: false, preserveDrawingBuffer: false });
    if (this.gl) this.#initGl();
    else this.ctx = canvas.getContext('2d');
  }

  get filtersAvailable() { return !!this.gl; }

  #initGl() {
    const gl = this.gl;
    this.programs = {};
    for (const [name, body] of Object.entries(SHADERS))
      this.programs[name] = this.#program(HEADER + body + BRIGHTNESS);
    this.cableProgram = this.#program(HEADER + CABLE);
    this.ghostProgram = this.#program(HEADER + GHOST);
    const w = cableWeights();
    gl.useProgram(this.cableProgram.p);
    gl.uniform3fv(this.cableProgram.uWeights,
      w.at.flatMap((_, i) => [w.bright[i], w.notched[i], w.color[i]]));
    const buf = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, buf);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
    this.now = this.#texture();        // the game's picture, and the one before
    this.before = this.#texture();
    this.shown = this.#texture(true);  // the slow screen's, and the one before
    this.next = this.#texture(true);
    this.wire = this.#texture(true);   // what came through the cable
    this.pictures = 0;
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
  }

  // A picture on the graphics card, and with `target` a way to draw into it.
  #texture(target = false) {
    const gl = this.gl, t = { tex: gl.createTexture(), w: 0, h: 0,
      target: target && gl.createFramebuffer() };
    gl.bindTexture(gl.TEXTURE_2D, t.tex);
    for (const [k, v] of [['WRAP_S', 'CLAMP_TO_EDGE'], ['WRAP_T', 'CLAMP_TO_EDGE'],
        ['MIN_FILTER', 'LINEAR'], ['MAG_FILTER', 'LINEAR']])
      gl.texParameteri(gl.TEXTURE_2D, gl['TEXTURE_' + k], gl[v]);
    return t;
  }

  // Draws `from` into the texture `to` with one of the programs above.
  #pass(prog, from, to, width, height, more) {
    const gl = this.gl;
    if (to.w !== width || to.h !== height) {
      gl.bindTexture(gl.TEXTURE_2D, to.tex);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, width, height, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
      to.w = width; to.h = height;
    }
    gl.bindFramebuffer(gl.FRAMEBUFFER, to.target);
    gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, to.tex, 0);
    gl.viewport(0, 0, width, height);
    gl.useProgram(prog.p);
    gl.bindTexture(gl.TEXTURE_2D, from.tex);
    gl.uniform1i(prog.uTex, 0);
    gl.uniform1f(prog.uDown, 1);
    gl.uniform2f(prog.uSrc, from.w, from.h);
    more(prog);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    return to;
  }

  // The slow screen's picture. Asked again for the same one it stays as it
  // is; without one from before, it starts from this.
  #ghost(fresh) {
    const gl = this.gl, { now } = this, same = t => t.w === now.w && t.h === now.h;
    if (!fresh && this.trail && same(this.shown)) return this.shown;
    const before = this.trail && same(this.before) ? this.before : now,
        shown = this.trail && same(this.shown) ? this.shown : now;
    this.#pass(this.ghostProgram, now, this.next, now.w, now.h, prog => {
      for (const [unit, t, at] of [[1, before, prog.uBefore], [2, shown, prog.uShown]]) {
        gl.activeTexture(gl.TEXTURE0 + unit);
        gl.bindTexture(gl.TEXTURE_2D, t.tex);
        gl.uniform1i(at, unit);
      }
      gl.activeTexture(gl.TEXTURE0);
    });
    [this.shown, this.next] = [this.next, this.shown];
    this.trail = true;
    return this.shown;
  }

  // The picture after the cable, several times as wide as before it.
  #wired(from) {
    const gl = this.gl, { kind, system } = this.cable, time = TIMING[system];
    // The Super Nintendo's and Nintendo 64's pictures can be half as wide.
    const wide = from.w <= time.dots / 2 ? 2 : 1,
      width = from.w * (time.dots === 256 ? 4 : 2 * wide);
    return this.#pass(this.cableProgram, from, this.wire, width, from.h, prog => {
      gl.uniform1f(prog.uTurns, time.turns / time.dots * wide);
      gl.uniform2f(prog.uPhase, this.pictures % 2 * time.picture, time.line);
      gl.uniform1i(prog.uOneWire, kind === 'composite' ? 1 : 0);
    });
  }

  // Compiles one fragment shader into a program, with where its settings go.
  #program(fragment) {
    const gl = this.gl;
    const compile = (type, src) => {
      const s = gl.createShader(type);
      gl.shaderSource(s, src);
      gl.compileShader(s);
      if (!gl.getShaderParameter(s, gl.COMPILE_STATUS))
        throw new Error('Shader: ' + gl.getShaderInfoLog(s));
      return s;
    };
    const p = gl.createProgram();
    gl.attachShader(p, compile(gl.VERTEX_SHADER, VERTEX));
    gl.attachShader(p, compile(gl.FRAGMENT_SHADER, fragment));
    gl.bindAttribLocation(p, 0, 'aPos');
    gl.linkProgram(p);
    if (!gl.getProgramParameter(p, gl.LINK_STATUS))
      throw new Error('Shader link: ' + gl.getProgramInfoLog(p));
    const u = name => gl.getUniformLocation(p, name);
    return Object.fromEntries([['p', p], ...['uTex', 'uSrc', 'uFine', 'uOut', 'uColor', 'uDown',
        'uWeights', 'uTurns', 'uPhase', 'uOneWire', 'uBefore', 'uShown', 'uBright']
        .map(n => [n, u(n)])]);
  }

  // The rectangle (device pixels) the picture occupies on the canvas.
  #layout() {
    const dpr = window.devicePixelRatio || 1;
    const cw = Math.max(1, Math.round(this.canvas.clientWidth * dpr));
    const ch = Math.max(1, Math.round(this.canvas.clientHeight * dpr));
    if (this.canvas.width !== cw || this.canvas.height !== ch) {
      this.canvas.width = cw;
      this.canvas.height = ch;
    }
    const { width: sw, height: sh, tall = 1 } = this.src;
    const ratio = (sw * this.aspect * this.stretch * tall) / sh;
    let h = Math.min(ch, cw / ratio);
    if (this.integerScale) h = wholeSize(h, sh, this.trim);
    const w = Math.round(h * ratio);
    h = Math.round(h);
    return { x: Math.floor((cw - w) / 2), y: Math.floor((ch - h) / 2), w, h, cw, ch };
  }

  // frame: { width, height, pitch, data } from Core.video()
  draw(frame) {
    if (this.crop) {
      const { left, right, top, bottom } = this.crop;
      frame = { ...frame, width: frame.width - left - right, height: frame.height - top - bottom,
                data: frame.data.subarray(top * frame.pitch + left * 4) };
    }
    this.show(frame, true);
  }

  // `fresh`: a new picture, not the last one drawn again.
  show(frame, fresh = false) {
    this.src = { width: frame.width, height: frame.height, tall: frame.interlaced ? 2 : 1 };
    this.last = frame;
    if (this.gl) this.#drawGl(frame, fresh); else this.#draw2d(frame);
  }

  redraw() { if (this.last) this.show(this.last); }

  // Where the picture is, to copy it from: { canvas, x, y, w, h }, or null with
  // none. The canvas holds it only until the browser shows the page, so this
  // is for just after a draw.
  place() {
    if (!this.last) return null;
    const { x, y, w, h } = this.#layout();
    return { canvas: this.canvas, x: Math.max(0, x), y: Math.max(0, y),
      w: Math.min(w, this.canvas.width), h: Math.min(h, this.canvas.height) };
  }

  // A point on the page -> the picture's own pixels, or null off the picture.
  toPicture(clientX, clientY, beyond = false) {
    if (!this.src) return null;
    const L = this.#layout(), r = this.canvas.getBoundingClientRect(),
      dpr = window.devicePixelRatio || 1;
    const x = Math.floor(((clientX - r.left) * dpr - L.x) * this.src.width / L.w);
    const y = Math.floor(((clientY - r.top) * dpr - L.y) * this.src.height / L.h);
    const inside = x >= 0 && y >= 0 && x < this.src.width && y < this.src.height;
    return inside || beyond ? { x, y } : null;
  }

  // How many of the console's dots a pixel of the page covers, for a mouse.
  // The Super Nintendo's picture comes with its dots doubled across.
  dotsPerPixel() {
    if (!this.src) return { x: 1, y: 1 };
    const L = this.#layout(), dpr = window.devicePixelRatio || 1;
    return { x: 256 * dpr / L.w, y: 224 * dpr / L.h };
  }

  // Black, when no game runs.
  clear() {
    this.last = null;
    this.trail = false;
    if (this.gl) { this.gl.clearColor(0, 0, 0, 1); this.gl.clear(this.gl.COLOR_BUFFER_BIT); }
    else this.ctx.clearRect(0, 0, this.canvas.width, this.canvas.height);
  }

  // Hands the picture to the graphics card, then draws it through the slow
  // screen and the cable, where on, and the filter.
  #drawGl(frame, fresh) {
    const gl = this.gl;
    const L = this.#layout();
    if (fresh) { this.pictures++; [this.now, this.before] = [this.before, this.now]; }
    const { now } = this;
    gl.bindTexture(gl.TEXTURE_2D, now.tex);
    gl.pixelStorei(gl.UNPACK_ROW_LENGTH, frame.pitch / 4);
    if (now.w !== frame.width || now.h !== frame.height) {
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, frame.width, frame.height, 0, gl.RGBA,
        gl.UNSIGNED_BYTE, frame.data);
      now.w = frame.width; now.h = frame.height;
    } else {
      gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, frame.width, frame.height, gl.RGBA,
        gl.UNSIGNED_BYTE, frame.data);
    }
    gl.pixelStorei(gl.UNPACK_ROW_LENGTH, 0);
    let picture = now;
    if (this.ghosting) picture = this.#ghost(fresh); else this.trail = false;
    if (this.cable) picture = this.#wired(picture);
    // The texture always samples linearly; the "sharp" shaders keep pixel
    // edges crisp themselves.
    gl.viewport(0, 0, L.cw, L.ch);
    gl.clearColor(0, 0, 0, 1);
    gl.clear(gl.COLOR_BUFFER_BIT);
    gl.viewport(L.x, L.ch - L.y - L.h, L.w, L.h);
    const prog = this.programs[this.filter] || this.programs.sharp;
    gl.useProgram(prog.p);
    gl.bindTexture(gl.TEXTURE_2D, picture.tex);
    gl.uniform1i(prog.uTex, 0);
    gl.uniform1f(prog.uDown, -1);
    gl.uniform2f(prog.uSrc, frame.width, frame.height);
    gl.uniform2f(prog.uFine, picture.w, picture.h);
    gl.uniform2f(prog.uOut, L.w, L.h);
    gl.uniform1f(prog.uBright, this.brightness);
    // Rows as written above, so let WebGL transpose into column order.
    gl.uniformMatrix3fv(prog.uColor, true, LCD_COLORS[this.lcdColors] || IDENTITY);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  }

  // The plain way, without WebGL2: sharp or smooth, and brightness.
  #draw2d(frame) {
    const L = this.#layout();
    if (!this.scratch || this.scratch.width !== frame.width ||
        this.scratch.height !== frame.height) {
      if (typeof OffscreenCanvas === 'function')
        this.scratch = new OffscreenCanvas(frame.width, frame.height);
      else {
        this.scratch = document.createElement('canvas');
        this.scratch.width = frame.width; this.scratch.height = frame.height;
      }
      this.scratchCtx = this.scratch.getContext('2d');
      this.image = new ImageData(frame.width, frame.height);
    }
    for (let y = 0; y < frame.height; y++)
      this.image.data.set(frame.data.subarray(y * frame.pitch, y * frame.pitch + frame.width * 4),
        y * frame.width * 4);
    if (this.brightness !== 1) {
      const to = Uint8Array.from({ length: 256 },
        (_, v) => Math.round(brighter(v / 255, this.brightness) * 255)), { data } = this.image;
      for (let i = 0; i < data.length; i++) if (i % 4 !== 3) data[i] = to[data[i]];
    }
    this.scratchCtx.putImageData(this.image, 0, 0);
    this.ctx.fillStyle = '#000';
    this.ctx.fillRect(0, 0, L.cw, L.ch);
    this.ctx.imageSmoothingEnabled = this.filter === 'smooth';
    this.ctx.drawImage(this.scratch, L.x, L.y, L.w, L.h);
  }
}

// A small PNG of a frame, for save-state slots.
export function thumbnail(frame, maxWidth = 160) {
  const c = document.createElement('canvas');
  c.width = frame.width; c.height = frame.height;
  const img = new ImageData(frame.width, frame.height);
  for (let y = 0; y < frame.height; y++)
    img.data.set(frame.data.subarray(y * frame.pitch, y * frame.pitch + frame.width * 4),
      y * frame.width * 4);
  c.getContext('2d').putImageData(img, 0, 0);
  const scale = Math.min(1, maxWidth / frame.width);
  const t = document.createElement('canvas');
  t.width = Math.round(frame.width * scale);
  t.height = Math.round(frame.height * scale / (frame.interlaced ? 2 : 1));
  const tc = t.getContext('2d');
  tc.imageSmoothingEnabled = true;
  tc.drawImage(c, 0, 0, t.width, t.height);
  return t.toDataURL('image/png');
}
