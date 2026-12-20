// The Hex theme's live preview on the settings page (themes.js): sources/menu-backdrop/index.html, the
// browser version of Sintools Hex Backdrop, drawn into a canvas. window.sintoolsHexPreview(canvas,
// {palette}) starts it and returns a function that stops it.
// Made by tools/hex-preview.py: change that page and run it, rather than editing the drawing here.
'use strict';

window.sintoolsHexPreview = function (canvas, opts = {}) {
	// ---------------------------------------------------------------- hex_grid.rs
	const SQRT3 = 1.7320508075688772, SIZE = 48, VIEW_W = 1600, VIEW_H = 900;
	const TRACER_COUNT = 10, TRACER_START_RADIUS = 520, WALK_LIMIT = 640, LATTICE_PERIOD = 11;
	const DIRS_A = [90, 210, 330], DIRS_B = [30, 150, 270];
	const EASE_OUT = [0, 0, 0.58, 1], EASE_IN_OUT = [0.42, 0, 0.58, 1];
	const LATTICE_KEYS = { s: [[0, .14], [.45, .3], [.72, .2], [1, .14]], e: EASE_IN_OUT };
	const TRACER_KEYS = { s: [[0, 16], [.7, -100], [1, -100]], e: [0.45, 0.05, 0.55, 0.95] };
	const NODE_ALPHA_KEYS = { s: [[0, 0], [.64, 0], [.68, 1], [.9, 0], [1, 0]], e: EASE_OUT };
	const NODE_SCALE_KEYS = { s: [[0, .4], [.64, .4], [.68, 1.5], [.9, .8], [1, .8]], e: EASE_OUT };
	const RING_SPAN = [0.64, 0.97];
	const TEAL = 0, BLUE = 1, VIOLET = 2;
	// Palettes. ?palette=crimson is the Sindruid Onyx2D look: black with red light and a rare bone accent.
	// cells: the lit cells' [fill rgb, stroke rgb, fill gain, stroke gain]: the sweep's teal / blue /
	//   violet slots, then the twinkles' common and rare slots. Gains are relative to the Onyx2D look.
	// tracers: [glow rgb, core rgb] per teal / blue / violet slot; tracerGlow scales the glow.
	const PALETTES = {
	  onyx: {
	    cells: [
	      [[94, 224, 196], [140, 235, 225], 1, 1], [[90, 170, 240], [130, 190, 255], 1, 1], [[170, 130, 255], [190, 160, 255], 1, 1],
	      [[94, 224, 196], [140, 235, 225], 1, 1], [[170, 130, 255], [190, 160, 255], 1, 1],
	    ],
	    tracers: [[[94, 224, 196], [255, 255, 255]], [[90, 160, 240], [255, 255, 255]], [[170, 130, 255], [255, 255, 255]]], tracerGlow: 1,
	    blobs: [[94, 224, 196, .11], [90, 150, 220, .10], [160, 130, 255, .06]],
	    bg: [[10, 14, 20], [6, 8, 12], [4, 5, 7]], glow1: [94, 224, 196, .028], glow2: [90, 140, 200, .03],
	    line: [170, 205, 230, 1], grain: 0, soft: 0,
	  },
	  crimson: {
	    cells: [
	      [[150, 16, 14], [214, 44, 32], 2, 1.6], [[200, 30, 22], [255, 84, 58], 1.54, 1.6], [[236, 222, 212], [246, 236, 226], .125, 1.1],
	      [[190, 24, 18], [255, 76, 52], 1.6, 1.2], [[236, 222, 212], [246, 238, 230], .14, 1],
	    ],
	    tracers: [[[232, 44, 30], [255, 222, 208]], [[176, 20, 14], [255, 200, 180]], [[214, 38, 28], [248, 240, 232]]], tracerGlow: 1.45,
	    blobs: [[210, 28, 20, .16], [130, 10, 10, .2], [255, 80, 52, .07]],
	    bg: [[12, 8, 9], [6, 4, 5], [2, 1, 1]], glow1: [170, 40, 28, .04], glow2: [190, 18, 14, .1],
	    line: [200, 78, 64, 1.36], grain: 0.045, soft: 1,
	  },
	};
	const PARAMS = new URLSearchParams(opts.palette ? { palette: opts.palette, fps: "30" } : { fps: "30" });
	const PAL = PALETTES[PARAMS.get("palette")] || PALETTES.onyx;

	function bezier(e, x) {
	  if (!e) return x;
	  if (x <= 0) return 0;
	  if (x >= 1) return 1;
	  const b = (t, a, c) => 3 * a * t * (1 - t) * (1 - t) + 3 * c * t * t * (1 - t) + t * t * t;
	  let lo = 0, hi = 1, t = x;
	  for (let i = 0; i < 20; i++) { t = (lo + hi) / 2; if (b(t, e[0], e[2]) < x) lo = t; else hi = t; }
	  return b(t, e[1], e[3]);
	}
	function sample(k, p) {
	  const s = k.s;
	  for (let i = 1; i < s.length; i++) {
	    if (p <= s[i][0]) {
	      const span = s[i][0] - s[i - 1][0];
	      return span > 0 ? s[i - 1][1] + (s[i][1] - s[i - 1][1]) * bezier(k.e, (p - s[i - 1][0]) / span) : s[i][1];
	    }
	  }
	  return s[s.length - 1][1];
	}
	const phase = (t, dur, delay) => { const x = (t - delay) / dur; return x - Math.floor(x); };
	const iteration = (t, dur, delay) => Math.floor((t - delay) / dur);
	const round2 = n => Math.round(n * 100) / 100;
	const axial = (q, r) => [SIZE * SQRT3 * (q + r * 0.5), SIZE * 1.5 * r];
	const rad = d => d * Math.PI / 180;
	function angleDist(a, b) { const d = (((a - b) % 360) + 360) % 360; return d > 180 ? 360 - d : d; }

	function latticeWalk() {
	  let p = null;
	  for (let i = 0; i < 20; i++) {
	    const q = Math.round((Math.random() * 2 - 1) * 8), r = Math.round((Math.random() * 2 - 1) * 6);
	    const [cx, cy] = axial(q, r);
	    if (cx * cx + cy * cy < TRACER_START_RADIUS ** 2) { const a = rad(60 * 2 - 30); p = [cx + SIZE * Math.cos(a), cy + SIZE * Math.sin(a)]; break; }
	  }
	  p = p || [0, SIZE];
	  const steps = 7 + Math.floor(Math.random() * 9), pts = [p];
	  let heading = Math.random() * 360, last = -1, setA = true;
	  for (let i = 0; i < steps; i++) {
	    if (p[0] * p[0] + p[1] * p[1] > WALK_LIMIT ** 2) heading = Math.atan2(-p[1], -p[0]) * 180 / Math.PI;
	    else heading += (Math.random() - 0.5) * 40;
	    const opts = (setA ? DIRS_A : DIRS_B).filter(d => last < 0 || d !== (last + 180) % 360)
	      .sort((a, b) => angleDist(a, heading) - angleDist(b, heading));
	    const dir = Math.random() < 0.78 ? opts[0] : opts[opts.length - 1];
	    p = [p[0] + Math.cos(rad(dir)) * SIZE, p[1] + Math.sin(rad(dir)) * SIZE];
	    pts.push(p); last = dir; setA = !setA;
	  }
	  return pts;
	}
	// The point s view units along a walk.
	function pathAt(walk, s) {
	  const i = Math.min(Math.max(0, Math.floor(s / SIZE)), walk.length - 2);
	  const u = Math.min(1, Math.max(0, s / SIZE - i)), a = walk[i], b = walk[i + 1];
	  return [a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u];
	}

	const tracers = [];
	for (let i = 0; i < TRACER_COUNT; i++) {
	  const roll = Math.random(), dur = round2(4.5 + Math.random() * 4.5);
	  tracers.push({ walk: latticeWalk(), tint: roll < .22 ? VIOLET : roll < .5 ? BLUE : TEAL, dur, delay: round2(-Math.random() * dur), iter: 0 });
	}

	// Light primitives, 16 floats each: kind, a.x, a.y, b.x | b.y, core half width, glow sigma,
	// intensity at a | intensity at b, glow rgb | white mix, ring apothem, tint slot, 0.
	// Kind 0: a comet piece from a to b (a == b: a glowing dot). Kind 1: a hex ring around a.
	const PRIM_FLOATS = 16, inst = new Float32Array(PRIM_FLOATS * 64);
	let nInst = 0;
	function pushPrim(kind, a, b, core, glow, ia, ib, tint, white, ring) {
	  if (nInst * PRIM_FLOATS >= inst.length) return;
	  const g = PAL.tracers[tint][0];
	  inst.set([kind, a[0], a[1], b[0], b[1], core, glow, ia, ib, g[0] / 255, g[1] / 255, g[2] / 255, white, ring, tint, 0], nInst++ * PRIM_FLOATS);
	}
	// Comets, landing nodes and rings for this frame, in hex view space (centre origin).
	function buildPrims(t) {
	  nInst = 0;
	  for (const tr of tracers) {
	    const it = iteration(t, tr.dur, tr.delay);
	    // Reroute on loop wrap, while the comet is parked off the end of its path.
	    if (it !== tr.iter) { tr.iter = it; tr.walk = latticeWalk(); }
	    const p = phase(t, tr.dur, tr.delay);
	    // The comet spans 16 of the path's 100 units: brightest at the head, gone at the tail.
	    const offset = sample(TRACER_KEYS, p);
	    const len = (tr.walk.length - 1) * SIZE, k = len / 100, span = 16 * k, head = (16 - offset) * k;
	    const fade = s => Math.max(0, 1 - (head - s) / span) ** 1.7;
	    const s0 = Math.max(0, -offset * k), s1 = Math.min(head, len);
	    if (offset > -100 && s1 > s0) {
	      for (let i = 0; i + 1 < tr.walk.length; i++) {
	        const a0 = i * SIZE, a1 = a0 + SIZE;
	        if (a1 < s0 || a0 > s1) continue;
	        const sa = Math.max(s0, a0), sb = Math.min(s1, a1);
	        pushPrim(0, pathAt(tr.walk, sa), pathAt(tr.walk, sb), 0.75, 2.2, fade(sa), fade(sb), tr.tint, 0.75, 0);
	      }
	      if (head <= len) { const h = pathAt(tr.walk, head); pushPrim(0, h, h, 1.25, 4.5, 0.95, 0.95, tr.tint, 0.85, 0); }
	    }
	    // Landing: a bright node, and a hex ring expanding from the corner.
	    const end = tr.walk[tr.walk.length - 1], na = sample(NODE_ALPHA_KEYS, p);
	    if (na > 0.001) { const sc = sample(NODE_SCALE_KEYS, p); pushPrim(0, end, end, 1.2 * sc, 3.6 * sc, na, na, tr.tint, 0.8, 0); }
	    if (p > RING_SPAN[0] && p < RING_SPAN[1]) {
	      const r = (p - RING_SPAN[0]) / (RING_SPAN[1] - RING_SPAN[0]), grow = 1 - (1 - r) ** 3, a = (1 - r) ** 1.6 * 0.8;
	      pushPrim(1, end, end, 0.42, 1.6, a, a, tr.tint, 0.45, 3 + 26 * grow);
	    }
	  }
	}

	// ---------------------------------------------------------------- menu_backdrop.rs
	const DRIFT_PAD = 1.16, DRIFT_DUR = 46, FADE_IN = 0.9;
	const BLOBS = [
	  [[.08, .12, .52, .46], PAL.blobs[0], PAL.blobs[0][3], .68, 19, 0],
	  [[.50, .50, .46, .40], PAL.blobs[1], PAL.blobs[1][3], .70, 23, -7],
	  [[.38, .34, .34, .30], PAL.blobs[2], PAL.blobs[2][3], .72, 16, -4],
	];
	const BLOB_KEYS = [[0, 0, 0, 1, .7], [.4, .08, -.06, 1.18, 1], [.7, -.06, .05, .92, .55], [1, 0, 0, 1, .7]];

	function driftPose(t) {
	  const p = (t / DRIFT_DUR) % 1;
	  const e = bezier(EASE_IN_OUT, p < .5 ? p * 2 : (p - .5) * 2);
	  const [a0, s0, a1, s1] = p < .5 ? [-2.4, 1.04, 3.2, 1.1] : [3.2, 1.1, -2.4, 1.04];
	  return [rad(a0 + (a1 - a0) * e), s0 + (s1 - s0) * e];
	}
	function blobPose(t, dur, delay) {
	  const x = (t - delay) / dur, p = x - Math.floor(x);
	  for (let i = 1; i < BLOB_KEYS.length; i++) {
	    const k1 = BLOB_KEYS[i];
	    if (p <= k1[0]) {
	      const k0 = BLOB_KEYS[i - 1], e = bezier(EASE_IN_OUT, (p - k0[0]) / (k1[0] - k0[0]));
	      return [1, 2, 3, 4].map(j => k0[j] + (k1[j] - k0[j]) * e);
	    }
	  }
	  return [0, 0, 1, .7];
	}

	const COMMON = `#version 300 es
	precision highp float;
	uniform vec2 u_css; uniform float u_dpr; uniform float u_hpx;
	vec2 cssAt(vec2 frag) { return vec2(frag.x, u_hpx - frag.y) / u_dpr; }
	float maskAt(vec2 css) {
	  float d = length((css - u_css * vec2(0.5, 0.46)) / (u_css * vec2(0.78, 0.68)));
	  return 1.0 - clamp((d - 0.12) / 0.66, 0.0, 1.0);
	}
	// A line of half-width h px at distance d px, filtered with a ~0.6 px gaussian so thin lines
	// don't stair-step: same light as the hard-edged line, a smooth profile, capped at full cover.
	float lineAA(float d, float h) {
	  float v = 0.36 + h * h / 3.0;
	  return min(2.0 * h * 0.3989423 * inversesqrt(v) * exp(-d * d / (2.0 * v)), 1.0);
	}
	float dither(vec2 px) { return (fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715)))) - 0.5) / 255.0; }
	`;
	const FULL_VS = `#version 300 es
	void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }`;
	const FULL_FS = COMMON + `
	uniform vec4 u_drift;     // mat2 columns: undoes rotate * scale about the menu centre
	uniform float u_latticeA;
	uniform float u_k;        // CSS px per view unit (drift scale excluded)
	uniform vec2 u_box;       // drift box half-size, view units
	uniform vec4 u_blob[6]; uniform vec3 u_blobK[3];
	uniform float u_time;     // sweep / twinkle clock, seconds
	uniform float u_cells;    // the hex layers' fade-in, 0..1
	uniform float u_reveal;   // seconds since the hex layers began fading in
	// Palette: gradient stops, corner glows, lattice line (rgb, gain), lit cell tints
	// (fill rgb + fill gain, stroke rgb + stroke gain: sweep teal / blue / violet, twinkle common / rare),
	// film grain (amount, seed) and soft blob edges.
	uniform vec3 u_bg[3]; uniform vec4 u_g1; uniform vec4 u_g2; uniform vec4 u_line;
	uniform vec4 u_fill[5]; uniform vec4 u_stroke[5];
	uniform vec2 u_grain; uniform float u_soft;
	out vec4 o;
	#define S 48.0
	#define SQ3 1.7320508
	#define APO 41.569219
	#define PI 3.14159265
	#define TAU 6.2831853
	float hash12(vec2 p) { vec3 p3 = fract(vec3(p.xyx) * .1031); p3 += dot(p3, p3.yzx + 33.33); return fract((p3.x + p3.y) * p3.z); }
	vec2 hash22(vec2 p) { vec3 p3 = fract(vec3(p.xyx) * vec3(.1031, .1030, .0973)); p3 += dot(p3, p3.yzx + 33.33); return fract((p3.xx + p3.yz) * p3.zy); }
	// Pointy-top lattice, circumradius 48, a cell on the origin: xy the offset from the cell's
	// centre, zw the centre (view units).
	vec4 hexCell(vec2 p) {
	  const vec2 r = vec2(1.0, SQ3);
	  vec2 q = p / (S * SQ3);
	  vec2 a = mod(q, r) - r * 0.5;
	  vec2 b = mod(q - r * 0.5, r) - r * 0.5;
	  vec2 g = dot(a, a) < dot(b, b) ? a : b;
	  return vec4(g, q - g) * (S * SQ3);
	}
	// Apothem metric: APO on the cell's edge.
	float hexRad(vec2 g) { vec2 a = abs(g); return max(dot(a, vec2(0.5, 0.8660254)), a.x); }
	float cornerDist(vec2 g) { vec2 a = abs(g); return min(length(a - vec2(0.0, S)), length(a - vec2(APO, S * 0.5))); }
	// A cell centre's axial (q, r): whole numbers, the same however the centre was reached.
	vec2 axial(vec2 c) {
	  float r = floor(c.y / (1.5 * S) + 0.5);
	  return vec2(floor(c.x / (S * SQ3) - r * 0.5 + 0.5), r);
	}
	float ringOf(vec2 c) { vec2 a = axial(c); return max(max(abs(a.x), abs(a.y)), abs(a.x + a.y)); }
	float easeOut(float x) { return 1.0 - (1.0 - x) * (1.0 - x); }
	// Radar sweep: sharp attack and a long comet tail.
	float aurora(float p) {
	  if (p < 0.04) return mix(0.05, 0.95, p / 0.04);
	  if (p < 0.14) return mix(0.95, 0.45, (p - 0.04) / 0.10);
	  if (p < 0.42) return mix(0.45, 0.12, (p - 0.14) / 0.28);
	  return mix(0.12, 0.05, (p - 0.42) / 0.58);
	}
	float twinkle(float p) {
	  if (p < 0.7) return 0.0;
	  if (p < 0.74) return easeOut((p - 0.7) / 0.04);
	  if (p < 0.88) return mix(1.0, 0.15, easeOut((p - 0.74) / 0.14));
	  return mix(0.15, 0.0, easeOut((p - 0.88) / 0.12));
	}
	// The sweep's teal, blue or violet slot by hue.
	int sweepSlot(float hue) { return hue > 0.82 ? 2 : hue > 0.5 ? 1 : 0; }
	// A lit cell, premultiplied: glassy fill brightening toward the edge, the edge stroke, and a
	// white flash as it lights.
	vec4 cell(float rad, float pxv, int slot, float a, float flash) {
	  vec4 fc = u_fill[slot], sc = u_stroke[slot];
	  float x = smoothstep(0.0, APO, rad);
	  float f = min(0.15 * fc.a * a * (0.2 + 0.8 * x * x), 1.0) * clamp((APO - rad) * pxv + 0.5, 0.0, 1.0);
	  float s = min(lineAA((APO - rad) * pxv, 0.55 * pxv) * a * 0.7 * sc.a, 1.0);
	  vec3 sw = mix(sc.rgb, vec3(1.0), 0.6 * clamp(flash, 0.0, 1.0));
	  return vec4(fc.rgb * f + sw * s, clamp(f + s, 0.0, 1.0));
	}
	// The animated light of the cell centred at cc (the spiral sweep in rings 0..3, twinkles
	// further out), at offset g from its centre.
	vec4 cellFx(vec2 cc, vec2 g, float pxv) {
	  float rad = hexRad(g);
	  float ring = ringOf(cc);
	  if (ring <= 3.0) {
	    float an = ring < 0.5 ? 0.0 : atan(cc.y, cc.x);
	    float ph = fract((u_time - ((an + PI) / TAU * 8.0 + ring * 0.45)) / 8.0);
	    return cell(rad, pxv, sweepSlot((sin(an * 2.0 + ring) + 1.0) * 0.5), aurora(ph), exp(-ph * 45.0));
	  }
	  if (ring <= 9.0 && abs(cc.x) < 760.0 && abs(cc.y) < 420.0) {
	    // A different handful of cells each cycle; they pop in from 80% size, then settle.
	    vec2 id = axial(cc) * 7.0 + 0.5;
	    vec2 hh = hash22(id);
	    float dur = 5.0 + 7.0 * hh.x;
	    float x = u_time / dur + hh.y;
	    float p = fract(x);
	    float a = step(hash12(id + floor(x) * 3.7), 0.11) * twinkle(p);
	    if (a > 0.0) {
	      float grow = 0.8 + 0.2 * easeOut(clamp((p - 0.7) / 0.07, 0.0, 1.0));
	      return cell(rad / grow, pxv * grow, hash12(id + 9.1) < 0.3 ? 4 : 3, a, smoothstep(0.8, 0.72, p));
	    }
	  }
	  return vec4(0.0);
	}
	vec4 over(vec4 a, vec4 b) { return a + b * (1.0 - a.a); }
	// One aurora blob screen-blended over g.
	vec4 blob(vec4 g, vec2 css, vec4 box, vec4 col, vec3 bk) {
	  vec2 d = (css - box.xy) * bk.x;
	  float a = col.a * (1.0 - clamp(length(d) / bk.y, 0.0, 1.0));
	  float el = length(d / box.zw);
	  a *= mix(clamp((1.0 - el) * min(box.z, box.w) * u_dpr / bk.x + 0.5, 0.0, 1.0), smoothstep(1.0, 0.45, el), u_soft);
	  vec4 s = vec4(col.rgb * a, a);
	  return s + g - s * g;
	}
	// Film grain (crimson), luminance-scaled so the blacks stay black, then the dither.
	vec4 finish(vec3 col) {
	  vec2 gp = floor(gl_FragCoord.xy) + u_grain.y;
	  float n = fract(sin(dot(gp, vec2(12.9898, 78.233))) * 43758.5453) - 0.5;
	  col += col * n * u_grain.x * 6.0 + n * u_grain.x * 0.02;
	  return vec4(col + dither(gl_FragCoord.xy), 1.0);
	}
	void main() {
	  vec2 css = cssAt(gl_FragCoord.xy); vec2 uv = css / u_css;
	  vec3 c = uv.y < 0.55 ? mix(u_bg[0], u_bg[1], uv.y / 0.55) : mix(u_bg[1], u_bg[2], (uv.y - 0.55) / 0.45);
	  float g2 = u_g2.a * (1.0 - clamp(length((css - u_css * vec2(0.84, 0.82)) / vec2(720.0, 440.0)) / 0.60, 0.0, 1.0));
	  c = c * (1.0 - g2) + u_g2.rgb * g2;
	  float g1 = u_g1.a * (1.0 - clamp(length((css - u_css * vec2(0.2, 0.18)) / vec2(880.0, 480.0)) / 0.62, 0.0, 1.0));
	  c = c * (1.0 - g1) + u_g1.rgb * g1;
	  // Outside the focus mask only the gradient shows.
	  float m = maskAt(css);
	  if (m <= 0.0) { o = finish(c); return; }
	  mat2 driftInv = mat2(u_drift.xy, u_drift.zw);
	  vec2 v = (driftInv * (css - u_css * 0.5)) / u_k;
	  float pxPerView = u_k * u_dpr / length(u_drift.xy);
	  vec4 h = hexCell(v);
	  vec2 g = h.xy, cc = h.zw;
	  float rad = hexRad(g);
	  // The hex layers grow out from the middle as they first fade in.
	  float rev = smoothstep(0.0, 1.0, u_reveal * 1.7 - length(v) / 650.0);
	  // Lattice: a 1px line with a faint halo and small joints at the corners, inside the drift box.
	  float inBox = step(abs(v.x), u_box.x) * step(abs(v.y), u_box.y) * smoothstep(1100.0, 1000.0, length(v)) * rev;
	  float e = (APO - rad) * pxPerView;
	  float line = lineAA(e, 0.45 * pxPerView);
	  float halo = exp(-e * e / (12.0 * u_dpr * u_dpr));
	  float jd = cornerDist(g) * pxPerView;
	  float joint = exp(-jd * jd / (3.0 * u_dpr * u_dpr));
	  float la = min(u_latticeA * u_line.a * (0.5 * line + 0.05 * halo + 0.38 * joint), 1.0) * inBox;
	  // The sweep, per pixel too, so its light spills smoothly along the edges near it.
	  // (It only reaches 4.3 cells out, so the angle is only worked out there.)
	  float rF = length(v) / (S * SQ3);
	  float spill = 0.0;
	  vec3 ss = vec3(0.0);
	  if (rF < 4.3) {
	    float ang = atan(v.y, v.x);
	    float sweep = fract((u_time - ((ang + PI) / TAU * 8.0 + rF * 0.45)) / 8.0);
	    vec4 st = u_stroke[sweepSlot((sin(ang * 2.0 + rF) + 1.0) * 0.5)];
	    spill = max(aurora(sweep) - 0.05, 0.0) / 0.9 * smoothstep(4.3, 2.7, rF) * 0.6 * inBox * u_cells * min(st.a, 1.0);
	    ss = st.rgb;
	  }
	  vec4 lat = vec4(u_line.rgb * la + ss * spill * (0.55 * line + 0.22 * halo + 0.5 * joint),
	                  clamp(la + spill * (0.55 * line + 0.22 * halo), 0.0, 1.0));
	  lat = blob(lat, css, u_blob[0], u_blob[1], u_blobK[0]);
	  lat = blob(lat, css, u_blob[2], u_blob[3], u_blobK[1]);
	  lat = blob(lat, css, u_blob[4], u_blob[5], u_blobK[2]);
	  vec3 col = c * (1.0 - m * lat.a) + m * lat.rgb;

	  // Animated cells. A lit cell's edge stroke straddles the edge, so pixels next to an edge also
	  // take the light of the cell across it (no hard cut where one cell ends).
	  vec4 fx = vec4(0.0);
	  if (ringOf(cc) <= 10.0) {
	    fx = cellFx(cc, g, pxPerView);
	    vec2 a = abs(g), sg = vec2(g.x < 0.0 ? -1.0 : 1.0, g.y < 0.0 ? -1.0 : 1.0);
	    vec3 de = APO - vec3(a.x, dot(a, vec2(0.5, 0.8660254)), dot(a, vec2(-0.5, 0.8660254)));
	    float near = 3.0 / pxPerView;
	    if (de.x < near) { vec2 n = vec2(2.0 * APO * sg.x, 0.0); fx = over(fx, cellFx(cc + n, g - n, pxPerView)); }
	    if (de.y < near) { vec2 n = vec2(APO * sg.x, 2.0 * APO * 0.8660254 * sg.y); fx = over(fx, cellFx(cc + n, g - n, pxPerView)); }
	    if (de.z < near) { vec2 n = vec2(-APO * sg.x, 2.0 * APO * 0.8660254 * sg.y); fx = over(fx, cellFx(cc + n, g - n, pxPerView)); }
	  }
	  fx *= m * u_cells * rev;
	  o = finish(col * (1.0 - fx.a) + fx.rgb);
	}`;
	// hex_grid's light primitives, one instance each (PRIM_FLOATS floats).
	const PRIM_VS = `#version 300 es
	layout(location = 0) in vec2 a_corner;
	layout(location = 1) in vec4 i_a; // kind, a.x, a.y, b.x
	layout(location = 2) in vec4 i_b; // b.y, core half width, glow sigma, intensity at a
	layout(location = 3) in vec4 i_c; // intensity at b, glow rgb
	layout(location = 4) in vec4 i_d; // white mix, ring apothem, tint slot
	uniform vec2 u_css; uniform vec4 u_view4;
	flat out vec4 v_a; flat out vec4 v_b; flat out vec4 v_c; flat out vec4 v_d;
	out vec2 v_q;
	void main() {
	  v_a = i_a; v_b = i_b; v_c = i_c; v_d = i_d;
	  vec2 a = i_a.yz, b = vec2(i_a.w, i_b.x);
	  float pad = i_b.y + i_b.z * 3.2 + 1.0;
	  vec2 lo, hi;
	  if (i_a.x < 0.5) { lo = min(a, b) - pad; hi = max(a, b) + pad; }
	  else { float r = i_d.y * 1.1547 + pad; lo = a - r; hi = a + r; }
	  v_q = mix(lo, hi, a_corner * 0.5 + 0.5);
	  vec2 css = u_css * 0.5 + mat2(u_view4.xy, u_view4.zw) * v_q;
	  gl_Position = vec4(css / u_css * 2.0 - 1.0, 0.0, 1.0);
	  gl_Position.y = -gl_Position.y;
	}`;
	// Additive light: a comet piece (intensity graded from a to b) or a hex ring, a crisp core
	// mixed toward the palette's core colour (white for Onyx) over a soft coloured glow.
	const PRIM_FS = COMMON + `
	uniform float u_pxPerView; uniform float u_fade; uniform vec3 u_core[3]; uniform float u_glowGain;
	flat in vec4 v_a; flat in vec4 v_b; flat in vec4 v_c; flat in vec4 v_d;
	in vec2 v_q;
	out vec4 o;
	float hexRad(vec2 g) { vec2 a = abs(g); return max(dot(a, vec2(0.5, 0.8660254)), a.x); }
	void main() {
	  vec2 a = v_a.yz, b = vec2(v_a.w, v_b.x);
	  float d, i;
	  if (v_a.x < 0.5) {
	    vec2 ab = b - a;
	    float t = clamp(dot(v_q - a, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
	    d = length(v_q - a - ab * t);
	    i = mix(v_b.w, v_c.x, t);
	  } else {
	    d = abs(hexRad(v_q - a) - v_d.y);
	    i = v_b.w;
	  }
	  float core = lineAA(d * u_pxPerView, max(v_b.y * u_pxPerView, 0.55));
	  float glow = exp(-d * d / (2.0 * v_b.z * v_b.z));
	  vec3 rgb = v_c.yzw;
	  vec3 c = (mix(rgb, u_core[int(v_d.z + 0.5)], v_d.x) * core + rgb * glow * 0.55 * u_glowGain) * i;
	  o = vec4(c * maskAt(cssAt(gl_FragCoord.xy)) * u_fade, 0.0);
	}`;


	const gl = canvas.getContext("webgl2", { alpha: false, antialias: false, depth: false, stencil: false, powerPreference: "high-performance" });
	function program(vs, fs) {
	  const p = gl.createProgram();
	  for (const [type, src] of [[gl.VERTEX_SHADER, vs], [gl.FRAGMENT_SHADER, fs]]) {
	    const s = gl.createShader(type); gl.shaderSource(s, src); gl.compileShader(s);
	    if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(s));
	    gl.attachShader(p, s);
	  }
	  gl.linkProgram(p);
	  if (!gl.getProgramParameter(p, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(p));
	  const u = {};
	  for (let i = 0, n = gl.getProgramParameter(p, gl.ACTIVE_UNIFORMS); i < n; i++) {
	    const name = gl.getActiveUniform(p, i).name.replace(/\[0\]$/, "");
	    u[name] = gl.getUniformLocation(p, name);
	  }
	  return { p, u };
	}
	const full = program(FULL_VS, FULL_FS), prim = program(PRIM_VS, PRIM_FS);
	const emptyVao = gl.createVertexArray();
	const instVao = gl.createVertexArray();
	gl.bindVertexArray(instVao);
	const qb = gl.createBuffer();
	gl.bindBuffer(gl.ARRAY_BUFFER, qb);
	gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
	gl.enableVertexAttribArray(0); gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
	const instBuf = gl.createBuffer();
	gl.bindBuffer(gl.ARRAY_BUFFER, instBuf);
	for (let i = 0; i < 4; i++) {
	  gl.enableVertexAttribArray(1 + i);
	  gl.vertexAttribPointer(1 + i, 4, gl.FLOAT, false, PRIM_FLOATS * 4, i * 16);
	  gl.vertexAttribDivisor(1 + i, 1);
	}
	gl.bindVertexArray(null);

	const params = PARAMS;
	const fpsCap = +params.get("fps") || 0;
	const frozenAt = params.has("at") ? +params.get("at") : null;  // testing: freeze the clock (epoch s)
	const noTracers = params.get("tracers") === "0";                 // testing: no tracers (they're random)
	// The drift and sweep run on the wall clock (epoch seconds) so transitions/hex-wave.shader, which
	// gets the same clock from scripts/onyx-hex.lua, lands its cells exactly on this lattice.
	const n255 = c => [c[0] / 255, c[1] / 255, c[2] / 255];
	const BG = new Float32Array(PAL.bg.flatMap(n255)), G1 = [...n255(PAL.glow1), PAL.glow1[3]], G2 = [...n255(PAL.glow2), PAL.glow2[3]];
	const LINE = [...n255(PAL.line), PAL.line[3]];
	const FILL = new Float32Array(PAL.cells.flatMap(c => [...n255(c[0]), c[2]]));
	const STROKE = new Float32Array(PAL.cells.flatMap(c => [...n255(c[1]), c[3]]));
	const CORE = new Float32Array(PAL.tracers.flatMap(t => n255(t[1])));
	const grain = params.has("grain") ? +params.get("grain") : PAL.grain;
	let readyAt = null, lastFrame = 0, running = true, rafId = 0;
	function frame(now) {
	  rafId = running ? requestAnimationFrame(frame) : 0;
	  if (fpsCap && now - lastFrame < 1000 / fpsCap - 1) return;
	  lastFrame = now;
	  if (readyAt === null) readyAt = now;

	  const dpr = Math.min(2, window.devicePixelRatio || 1);
	  const cw = Math.max(1, canvas.clientWidth), ch = Math.max(1, canvas.clientHeight);
	  const bw = Math.round(cw * dpr), bh = Math.round(ch * dpr);
	  if (canvas.width !== bw || canvas.height !== bh) { canvas.width = bw; canvas.height = bh; }
	  const t = frozenAt ?? (performance.timeOrigin + now) / 1000;
	  const since = frozenAt !== null ? 10 : (now - readyAt) / 1000;

	  gl.viewport(0, 0, bw, bh);
	  gl.disable(gl.BLEND);
	  const [ang, sc] = driftPose(t);
	  const fade = bezier([0.25, 0.1, 0.25, 1], Math.min(1, since / FADE_IN));
	  const k = Math.max(cw * DRIFT_PAD / VIEW_W, ch * DRIFT_PAD / VIEW_H);
	  const latticeA = sample(LATTICE_KEYS, phase(t, LATTICE_PERIOD, 0));

	  gl.useProgram(full.p);
	  gl.uniform2f(full.u.u_css, cw, ch); gl.uniform1f(full.u.u_dpr, dpr); gl.uniform1f(full.u.u_hpx, bh);
	  const ci = Math.cos(-ang) / sc, si = Math.sin(-ang) / sc;
	  gl.uniform4f(full.u.u_drift, ci, si, -si, ci);
	  gl.uniform1f(full.u.u_latticeA, latticeA * fade);
	  gl.uniform1f(full.u.u_k, k);
	  gl.uniform2f(full.u.u_box, cw * DRIFT_PAD * 0.5 / k, ch * DRIFT_PAD * 0.5 / k);
	  // Wraps on a whole number of 8 s sweeps, so the shader's float keeps it precise.
	  gl.uniform1f(full.u.u_time, t % 2400);
	  gl.uniform1f(full.u.u_cells, fade);
	  gl.uniform1f(full.u.u_reveal, since);
	  const blob = new Float32Array(24), blobK = new Float32Array(9);
	  BLOBS.forEach(([b, c, a, stop, dur, delay], i) => {
	    const [tx, ty, s, op] = blobPose(t, dur, delay), w = b[2] * cw, h = b[3] * ch;
	    blob.set([b[0] * cw + w * (0.5 + tx), b[1] * ch + h * (0.5 + ty), w / 2, h / 2, c[0] / 255, c[1] / 255, c[2] / 255, a * op], i * 8);
	    blobK.set([1 / s, stop * Math.hypot(w, h) / 2, 0], i * 3);
	  });
	  gl.uniform4fv(full.u.u_blob, blob); gl.uniform3fv(full.u.u_blobK, blobK);
	  gl.uniform3fv(full.u.u_bg, BG); gl.uniform4fv(full.u.u_g1, G1); gl.uniform4fv(full.u.u_g2, G2); gl.uniform4fv(full.u.u_line, LINE);
	  gl.uniform4fv(full.u.u_fill, FILL); gl.uniform4fv(full.u.u_stroke, STROKE);
	  gl.uniform2f(full.u.u_grain, grain, (now * 0.06) % 97); gl.uniform1f(full.u.u_soft, PAL.soft);
	  gl.bindVertexArray(emptyVao);
	  gl.drawArrays(gl.TRIANGLES, 0, 3);

	  if (noTracers) nInst = 0; else buildPrims(t);
	  if (fade > 0 && nInst > 0) {
	    // Additive light over the opaque backdrop, in the drifting lattice frame.
	    const vs = sc * k;
	    gl.enable(gl.BLEND); gl.blendFunc(gl.ONE, gl.ONE);
	    gl.useProgram(prim.p);
	    gl.uniform2f(prim.u.u_css, cw, ch); gl.uniform1f(prim.u.u_dpr, dpr); gl.uniform1f(prim.u.u_hpx, bh);
	    gl.uniform4f(prim.u.u_view4, Math.cos(ang) * vs, Math.sin(ang) * vs, -Math.sin(ang) * vs, Math.cos(ang) * vs);
	    gl.uniform1f(prim.u.u_pxPerView, vs * dpr); gl.uniform1f(prim.u.u_fade, fade);
	    gl.uniform3fv(prim.u.u_core, CORE); gl.uniform1f(prim.u.u_glowGain, PAL.tracerGlow);
	    gl.bindVertexArray(instVao);
	    gl.bindBuffer(gl.ARRAY_BUFFER, instBuf);
	    gl.bufferData(gl.ARRAY_BUFFER, inst.subarray(0, nInst * PRIM_FLOATS), gl.STREAM_DRAW);
	    gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, nInst);
	  }
	  gl.bindVertexArray(null);
	}
	// Draws only while the card shows.
	const vis = new IntersectionObserver(es => {
	  const shown = es.some(e => e.isIntersecting) && !document.hidden;
	  running = shown;
	  if (shown && !rafId) rafId = requestAnimationFrame(frame);
	});
	vis.observe(canvas);
	rafId = requestAnimationFrame(frame);
	return () => { running = false; vis.disconnect(); if (rafId) cancelAnimationFrame(rafId); rafId = 0; gl.getExtension("WEBGL_lose_context")?.loseContext(); };
};
