/**
 * QuickShape-style stroke recogniser: turns a hand-drawn stroke into the clean shape it resembles.
 * Pure geometry, unit-agnostic (the editor feeds page points). See recognize.test.ts for the cases.
 */

export interface Pt { x: number; y: number }

export type Recognized =
  | { kind: "line"; from: Pt; to: Pt }
  /** rx/ry are semi-axes; rotation in degrees, clockwise (y down). A circle has rx === ry and rotation 0. */
  | { kind: "circle" | "ellipse"; cx: number; cy: number; rx: number; ry: number; rotation: number }
  /** width is measured along `rotation`. */
  | { kind: "rectangle" | "square"; cx: number; cy: number; width: number; height: number; rotation: number }
  | { kind: "triangle" | "polygon"; points: Pt[] }
  | { kind: "polyline"; points: Pt[] };

export interface RecognizeOptions {
  /** Strokes shorter than this (path length) are never snapped. Default 12. */
  minLength?: number;
}

const DEG = 180 / Math.PI;
const dist = (a: Pt, b: Pt) => Math.hypot(a.x - b.x, a.y - b.y);

function pathLength(p: Pt[]): number {
  let l = 0;
  for (let i = 1; i < p.length; i++) l += dist(p[i - 1], p[i]);
  return l;
}

/** Evenly spaced points along the path (n + 1 points, first and last preserved). */
function resample(p: Pt[], n: number): Pt[] {
  const total = pathLength(p);
  if (total === 0) return [p[0]];
  const step = total / n;
  const out: Pt[] = [p[0]];
  let acc = 0;
  let next = step;
  for (let i = 1; i < p.length && out.length < n; i++) {
    const seg = dist(p[i - 1], p[i]);
    while (seg > 0 && acc + seg >= next && out.length < n) {
      const t = (next - acc) / seg;
      out.push({ x: p[i - 1].x + (p[i].x - p[i - 1].x) * t, y: p[i - 1].y + (p[i].y - p[i - 1].y) * t });
      next += step;
    }
    acc += seg;
  }
  out.push(p[p.length - 1]);
  return out;
}

function bbox(p: Pt[]) {
  let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
  for (const q of p) {
    if (q.x < x0) x0 = q.x;
    if (q.y < y0) y0 = q.y;
    if (q.x > x1) x1 = q.x;
    if (q.y > y1) y1 = q.y;
  }
  return { x0, y0, x1, y1, w: x1 - x0, h: y1 - y0, diag: Math.hypot(x1 - x0, y1 - y0) };
}

/** Distance from p to segment ab. */
function segDist(p: Pt, a: Pt, b: Pt): number {
  const dx = b.x - a.x, dy = b.y - a.y;
  const l2 = dx * dx + dy * dy;
  if (l2 === 0) return dist(p, a);
  const t = Math.max(0, Math.min(1, ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2));
  return Math.hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy));
}

/** Distance from p to the infinite line through a and b. */
function lineDist(p: Pt, a: Pt, b: Pt): number {
  const dx = b.x - a.x, dy = b.y - a.y;
  const l = Math.hypot(dx, dy);
  return l === 0 ? dist(p, a) : Math.abs((p.x - a.x) * dy - (p.y - a.y) * dx) / l;
}

/** Ramer-Douglas-Peucker on p[lo..hi]; returns kept indices (sorted, including lo and hi). */
function rdp(p: Pt[], lo: number, hi: number, eps: number): number[] {
  const keep = new Set<number>([lo, hi]);
  const stack: [number, number][] = [[lo, hi]];
  while (stack.length) {
    const [a, b] = stack.pop()!;
    let worst = -1, wd = 0;
    for (let i = a + 1; i < b; i++) {
      const d = segDist(p[i], p[a], p[b]);
      if (d > wd) { wd = d; worst = i; }
    }
    if (worst >= 0 && wd > eps) {
      keep.add(worst);
      stack.push([a, worst], [worst, b]);
    }
  }
  return [...keep].sort((x, y) => x - y);
}

function turning(a: Pt, b: Pt, c: Pt): number {
  const a1 = Math.atan2(b.y - a.y, b.x - a.x);
  const a2 = Math.atan2(c.y - b.y, c.x - b.x);
  let d = Math.abs(a2 - a1) * DEG;
  if (d > 180) d = 360 - d;
  return d;
}

const CORNER_MIN_TURN = 30; // degrees: smaller turns are not "clear" corners

/**
 * Corner detection: RDP, then repeatedly drop the least significant vertex (small turn or tiny
 * adjacent segment). Returns indices into p. For closed loops the first vertex is not forced.
 */
function corners(p: Pt[], closed: boolean, eps: number, totalLen: number): number[] {
  let idx: number[];
  if (closed) {
    // Split the loop at the point farthest from the start so both halves are open paths.
    let far = 0, fd = -1;
    for (let i = 0; i < p.length; i++) {
      const d = dist(p[i], p[0]);
      if (d > fd) { fd = d; far = i; }
    }
    const a = rdp(p, 0, far, eps);
    const b = rdp(p, far, p.length - 1, eps);
    idx = [...a, ...b.slice(1)];
    // The last point is (almost) the first one: treat the loop as cyclic without the duplicate.
    if (dist(p[idx[idx.length - 1]], p[idx[0]]) < totalLen * 0.05) idx.pop();
  } else {
    idx = rdp(p, 0, p.length - 1, eps);
  }
  const minSeg = totalLen * 0.05;
  for (;;) {
    const n = idx.length;
    const lo = closed ? 0 : 1;
    const hi = closed ? n : n - 1;
    if (n <= (closed ? 3 : 2)) break;
    let worst = -1, wScore = Infinity;
    for (let k = lo; k < hi; k++) {
      const a = p[idx[(k - 1 + n) % n]], b = p[idx[k]], c = p[idx[(k + 1) % n]];
      const t = turning(a, b, c);
      const short = Math.min(dist(a, b), dist(b, c)) < minSeg;
      if (t < CORNER_MIN_TURN || short) {
        // Score: tiny turns first; short segments are scored by turn too so real corners survive.
        const score = short ? t * 0.5 : t;
        if (score < wScore) { wScore = score; worst = k; }
      }
    }
    if (worst < 0) break;
    idx.splice(worst, 1);
  }
  return idx;
}

interface Line { px: number; py: number; dx: number; dy: number }

/** Total-least-squares line through the points. */
function fitLine(pts: Pt[]): Line | null {
  if (pts.length < 2) return null;
  let mx = 0, my = 0;
  for (const q of pts) { mx += q.x; my += q.y; }
  mx /= pts.length; my /= pts.length;
  let sxx = 0, syy = 0, sxy = 0;
  for (const q of pts) {
    const x = q.x - mx, y = q.y - my;
    sxx += x * x; syy += y * y; sxy += x * y;
  }
  const th = 0.5 * Math.atan2(2 * sxy, sxx - syy);
  return { px: mx, py: my, dx: Math.cos(th), dy: Math.sin(th) };
}

function intersect(a: Line, b: Line): Pt | null {
  const cross = a.dx * b.dy - a.dy * b.dx;
  if (Math.abs(cross) < 0.2) return null;
  const t = ((b.px - a.px) * b.dy - (b.py - a.py) * b.dx) / cross;
  return { x: a.px + a.dx * t, y: a.py + a.dy * t };
}

function project(p: Pt, l: Line): Pt {
  const t = (p.x - l.px) * l.dx + (p.y - l.py) * l.dy;
  return { x: l.px + l.dx * t, y: l.py + l.dy * t };
}

/** Points of p between index i and j (cyclic when closed), inner 70 % only (away from rounded corners). */
function spanPoints(p: Pt[], i: number, j: number, closed: boolean): Pt[] {
  const n = p.length;
  const out: Pt[] = [];
  const len = closed ? (j - i + n) % n || n : j - i;
  const from = Math.floor(len * 0.15);
  const to = Math.ceil(len * 0.85);
  for (let k = from; k <= to; k++) out.push(p[(i + k) % n]);
  return out;
}

function refine(p: Pt[], idx: number[], closed: boolean, D: number): Pt[] {
  const n = idx.length;
  const verts = idx.map((i) => p[i]);
  const edges: (Line | null)[] = [];
  const edgeCount = closed ? n : n - 1;
  for (let e = 0; e < edgeCount; e++) edges.push(fitLine(spanPoints(p, idx[e], idx[(e + 1) % n], closed)));
  const out: Pt[] = [];
  for (let v = 0; v < n; v++) {
    const prev = closed ? edges[(v - 1 + n) % n] : v > 0 ? edges[v - 1] : null;
    const next = closed ? edges[v] : v < n - 1 ? edges[v] : null;
    if (prev && next) {
      const q = intersect(prev, next);
      out.push(q && dist(q, verts[v]) < 0.25 * D ? q : verts[v]);
    } else if (next) out.push(project(verts[v], next));
    else if (prev) out.push(project(verts[v], prev));
    else out.push(verts[v]);
  }
  return out;
}

function polygonResidual(p: Pt[], poly: Pt[]): number {
  let sum = 0;
  for (const q of p) {
    let best = Infinity;
    for (let i = 0; i < poly.length; i++) best = Math.min(best, segDist(q, poly[i], poly[(i + 1) % poly.length]));
    sum += best;
  }
  return sum / p.length;
}

function polylineMaxDev(p: Pt[], poly: Pt[]): number {
  let worst = 0;
  for (const q of p) {
    let best = Infinity;
    for (let i = 0; i + 1 < poly.length; i++) best = Math.min(best, segDist(q, poly[i], poly[i + 1]));
    worst = Math.max(worst, best);
  }
  return worst;
}

interface EllipseFit { cx: number; cy: number; a: number; b: number; phi: number; meanErr: number; maxErr: number; meanDist: number }

function fitEllipse(p: Pt[]): EllipseFit | null {
  let cx = 0, cy = 0;
  for (const q of p) { cx += q.x; cy += q.y; }
  cx /= p.length; cy /= p.length;
  let sxx = 0, syy = 0, sxy = 0;
  for (const q of p) {
    const x = q.x - cx, y = q.y - cy;
    sxx += x * x; syy += y * y; sxy += x * y;
  }
  const phi = 0.5 * Math.atan2(2 * sxy, sxx - syy);
  const c = Math.cos(phi), s = Math.sin(phi);
  let u4 = 0, v4 = 0, u2v2 = 0, u2 = 0, v2 = 0;
  const uv = p.map((q) => {
    const x = q.x - cx, y = q.y - cy;
    return [x * c + y * s, -x * s + y * c] as const;
  });
  for (const [u, v] of uv) {
    u4 += u ** 4; v4 += v ** 4; u2v2 += u * u * v * v; u2 += u * u; v2 += v * v;
  }
  const det = u4 * v4 - u2v2 * u2v2;
  if (Math.abs(det) < 1e-12) return null;
  const A = (u2 * v4 - u2v2 * v2) / det;
  const B = (u4 * v2 - u2v2 * u2) / det;
  if (A <= 0 || B <= 0) return null;
  const a = 1 / Math.sqrt(A), b = 1 / Math.sqrt(B);
  let sum = 0, max = 0, dsum = 0;
  for (const [u, v] of uv) {
    const r = Math.sqrt((u / a) ** 2 + (v / b) ** 2);
    const e = Math.abs(r - 1);
    sum += e; max = Math.max(max, e);
    dsum += e * Math.hypot(u, v) / Math.max(r, 1e-9);
  }
  return { cx, cy, a, b, phi, meanErr: sum / p.length, maxErr: max, meanDist: dsum / p.length };
}

/** Kasa circle fit residual (rms of |d - r| / r), used to keep arcs freehand. */
function circleResidual(p: Pt[]): number {
  let sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0, sxz = 0, syz = 0, sz = 0;
  const n = p.length;
  for (const q of p) {
    const z = q.x * q.x + q.y * q.y;
    sx += q.x; sy += q.y; sxx += q.x * q.x; syy += q.y * q.y; sxy += q.x * q.y;
    sxz += q.x * z; syz += q.y * z; sz += z;
  }
  // Solve [sxx sxy sx; sxy syy sy; sx sy n] [A B C] = [sxz syz sz]
  const m = [[sxx, sxy, sx, sxz], [sxy, syy, sy, syz], [sx, sy, n, sz]];
  for (let i = 0; i < 3; i++) {
    let piv = i;
    for (let r = i + 1; r < 3; r++) if (Math.abs(m[r][i]) > Math.abs(m[piv][i])) piv = r;
    [m[i], m[piv]] = [m[piv], m[i]];
    if (Math.abs(m[i][i]) < 1e-12) return Infinity;
    for (let r = i + 1; r < 3; r++) {
      const f = m[r][i] / m[i][i];
      for (let c = i; c < 4; c++) m[r][c] -= f * m[i][c];
    }
  }
  const C = m[2][3] / m[2][2];
  const B = (m[1][3] - m[1][2] * C) / m[1][1];
  const A = (m[0][3] - m[0][1] * B - m[0][2] * C) / m[0][0];
  const cx = A / 2, cy = B / 2;
  const r2 = C + cx * cx + cy * cy;
  if (r2 <= 0) return Infinity;
  const r = Math.sqrt(r2);
  let s = 0;
  for (const q of p) s += (Math.hypot(q.x - cx, q.y - cy) - r) ** 2;
  return Math.sqrt(s / n) / r;
}

function snapAngleDeg(angle: number, tol: number): number | null {
  const k = Math.round(angle / 45);
  return Math.abs(angle - k * 45) < tol ? k * 45 : null;
}

function normDeg90(d: number): number {
  // to (-90, 90]
  let r = ((d % 180) + 180) % 180;
  if (r > 90) r -= 180;
  return r;
}

/** Recognises the stroke, or returns null when it should stay freehand. */
export function recognizeStroke(input: Pt[], opts: RecognizeOptions = {}): Recognized | null {
  const minLength = opts.minLength ?? 12;
  const raw: Pt[] = [];
  for (const q of input) if (!raw.length || dist(raw[raw.length - 1], q) > 1e-6) raw.push(q);
  if (raw.length < 3) return null;
  const L = pathLength(raw);
  const bb = bbox(raw);
  const D = bb.diag;
  if (L < minLength || D < minLength * 0.6) return null;
  if (L / D > 6.5) return null; // scribble: far longer than its extent
  const R = resample(raw, 120);
  const gap = dist(raw[0], raw[raw.length - 1]);
  const closed = gap <= 0.2 * L;

  if (!closed) {
    // --- straight line
    let dev = 0;
    for (const q of R) dev = Math.max(dev, lineDist(q, raw[0], raw[raw.length - 1]));
    if (gap > 0 && dev / gap < 0.04) {
      const ang = Math.atan2(raw[raw.length - 1].y - raw[0].y, raw[raw.length - 1].x - raw[0].x) * DEG;
      const snapped = snapAngleDeg(ang, 4);
      if (snapped === null) return { kind: "line", from: raw[0], to: raw[raw.length - 1] };
      const mid = { x: (raw[0].x + raw[raw.length - 1].x) / 2, y: (raw[0].y + raw[raw.length - 1].y) / 2 };
      const ux = Math.cos((snapped / DEG)), uy = Math.sin((snapped / DEG));
      const half = gap / 2;
      return { kind: "line", from: { x: mid.x - ux * half, y: mid.y - uy * half }, to: { x: mid.x + ux * half, y: mid.y + uy * half } };
    }
    // --- polyline with straight segments
    if (circleResidual(R) < 0.035) return null; // a smooth arc
    const idx = corners(R, false, D * 0.04, L);
    const interior = idx.length - 2;
    if (interior < 1 || interior > 6) return null;
    const pts = refine(R, idx, false, D);
    // Keep the exact ends of the stroke where they are (only snapped onto their edge line).
    if (polylineMaxDev(R, pts) > 0.07 * D) return null;
    return { kind: "polyline", points: pts };
  }

  // --- closed shapes
  const ell = fitEllipse(R);
  const eps = D * 0.04;
  const idx = corners(R, true, eps, L);
  const n = idx.length;
  let poly: Pt[] | null = null;
  let polyErr = Infinity;
  if (n >= 3 && n <= 8) {
    poly = refine(R, idx, true, D);
    polyErr = polygonResidual(R, poly);
  }
  const ellOk = !!ell && ell.maxErr < 0.16 && ell.meanErr < 0.07;
  const polyOk = !!poly && polyErr / D < 0.035;
  const usePoly = polyOk && (!ellOk || polyErr < 0.35 * ell!.meanDist);

  if (usePoly && poly) {
    if (n === 3) return { kind: "triangle", points: poly };
    if (n === 4) {
      const rect = asRectangle(poly);
      if (rect) return rect;
    }
    return { kind: "polygon", points: poly };
  }
  if (ellOk && ell) {
    let { a, b, phi } = ell;
    let rot = phi * DEG;
    if (a < b) { [a, b] = [b, a]; rot += 90; }
    rot = normDeg90(rot);
    if (b / a >= 0.85) {
      const r = Math.sqrt(a * b);
      return { kind: "circle", cx: ell.cx, cy: ell.cy, rx: r, ry: r, rotation: 0 };
    }
    if (Math.abs(rot) < 8) return { kind: "ellipse", cx: ell.cx, cy: ell.cy, rx: a, ry: b, rotation: 0 };
    if (Math.abs(rot) > 82) return { kind: "ellipse", cx: ell.cx, cy: ell.cy, rx: b, ry: a, rotation: 0 };
    return { kind: "ellipse", cx: ell.cx, cy: ell.cy, rx: a, ry: b, rotation: rot };
  }
  return null;
}

function asRectangle(c: Pt[]): Recognized | null {
  // interior angles near 90 degrees and opposite sides alike
  for (let i = 0; i < 4; i++) {
    const a = c[(i + 3) % 4], b = c[i], d = c[(i + 1) % 4];
    const t = turning(a, b, d); // exterior angle
    if (Math.abs(t - 90) > 22) return null;
  }
  const s = [0, 1, 2, 3].map((i) => dist(c[i], c[(i + 1) % 4]));
  const r1 = s[0] / s[2], r2 = s[1] / s[3];
  if (r1 < 0.7 || r1 > 1.43 || r2 < 0.7 || r2 > 1.43) return null;
  // Orientation: average of the four edge directions folded modulo 90 degrees.
  let sx = 0, sy = 0;
  for (let i = 0; i < 4; i++) {
    const e = Math.atan2(c[(i + 1) % 4].y - c[i].y, c[(i + 1) % 4].x - c[i].x);
    sx += Math.cos(4 * e); sy += Math.sin(4 * e);
  }
  let theta = (Math.atan2(sy, sx) / 4) * DEG; // (-45, 45]
  if (Math.abs(theta) < 8) theta = 0;
  const cos = Math.cos(theta / DEG), sin = Math.sin(theta / DEG);
  let umin = Infinity, umax = -Infinity, vmin = Infinity, vmax = -Infinity;
  for (const q of c) {
    const u = q.x * cos + q.y * sin, v = -q.x * sin + q.y * cos;
    umin = Math.min(umin, u); umax = Math.max(umax, u); vmin = Math.min(vmin, v); vmax = Math.max(vmax, v);
  }
  let w = umax - umin, h = vmax - vmin;
  const um = (umin + umax) / 2, vm = (vmin + vmax) / 2;
  const cx = um * cos - vm * sin, cy = um * sin + vm * cos;
  if (Math.abs(w - h) / Math.max(w, h) < 0.12) {
    const side = (w + h) / 2;
    w = side; h = side;
    return { kind: "square", cx, cy, width: w, height: h, rotation: theta };
  }
  return { kind: "rectangle", cx, cy, width: w, height: h, rotation: theta };
}

// ---------------------------------------------------------------- post-snap manipulation

function rotAround(p: Pt, c: Pt, scale: number, rad: number): Pt {
  const dx = p.x - c.x, dy = p.y - c.y;
  const cos = Math.cos(rad), sin = Math.sin(rad);
  return { x: c.x + (dx * cos - dy * sin) * scale, y: c.y + (dx * sin + dy * cos) * scale };
}

export function recognizedCenter(r: Recognized): Pt {
  switch (r.kind) {
    case "line": return { x: (r.from.x + r.to.x) / 2, y: (r.from.y + r.to.y) / 2 };
    case "circle": case "ellipse": case "rectangle": case "square": return { x: r.cx, y: r.cy };
    default: {
      const b = bbox(r.points);
      return { x: (b.x0 + b.x1) / 2, y: (b.y0 + b.y1) / 2 };
    }
  }
}

/** Scales and rotates a recognised shape around its centre (QuickShape: move the pointer while still holding). */
export function transformRecognized(r: Recognized, scale: number, degrees: number): Recognized {
  const c = recognizedCenter(r);
  const rad = degrees / DEG;
  switch (r.kind) {
    case "line": return { ...r, from: rotAround(r.from, c, scale, rad), to: rotAround(r.to, c, scale, rad) };
    case "circle": return { ...r, rx: r.rx * scale, ry: r.ry * scale };
    case "ellipse": return { ...r, rx: r.rx * scale, ry: r.ry * scale, rotation: r.rotation + degrees };
    case "rectangle": case "square": return { ...r, width: r.width * scale, height: r.height * scale, rotation: r.rotation + degrees };
    default: return { ...r, points: r.points.map((p) => rotAround(p, c, scale, rad)) };
  }
}

// ---------------------------------------------------------------- freehand clean-up

/** Light smoothing for ink that is sent to the document: moving average on interior points, then thinning. */
export function smoothStroke(p: Pt[], minStep = 0.4): Pt[] {
  if (p.length < 3) return p.slice();
  const out: Pt[] = [p[0]];
  for (let i = 1; i < p.length - 1; i++) {
    out.push({ x: (p[i - 1].x + 2 * p[i].x + p[i + 1].x) / 4, y: (p[i - 1].y + 2 * p[i].y + p[i + 1].y) / 4 });
  }
  out.push(p[p.length - 1]);
  // Thin out points that add nothing (closer than minStep to the previous kept point).
  const thin: Pt[] = [out[0]];
  for (let i = 1; i < out.length - 1; i++) if (dist(out[i], thin[thin.length - 1]) >= minStep) thin.push(out[i]);
  thin.push(out[out.length - 1]);
  return thin;
}
