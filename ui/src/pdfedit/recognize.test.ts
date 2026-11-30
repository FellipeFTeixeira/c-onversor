import { describe, expect, it } from "vitest";
import { recognizeStroke, smoothStroke, transformRecognized, type Pt } from "./recognize";

/** Deterministic PRNG so the jitter is reproducible. */
function rng(seed: number) {
  return () => {
    seed |= 0; seed = (seed + 0x6d2b79f5) | 0;
    let t = Math.imul(seed ^ (seed >>> 15), 1 | seed);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

/** Walks a polyline with a point every `step` units plus jitter (hand tremor) and a slow wobble. */
function trace(verts: Pt[], seed = 1, jitter = 1.2, step = 3): Pt[] {
  const r = rng(seed);
  const out: Pt[] = [];
  for (let i = 0; i + 1 < verts.length; i++) {
    const a = verts[i], b = verts[i + 1];
    const len = Math.hypot(b.x - a.x, b.y - a.y);
    const n = Math.max(1, Math.round(len / step));
    for (let k = 0; k < n; k++) {
      const t = k / n;
      out.push({ x: a.x + (b.x - a.x) * t + (r() - 0.5) * 2 * jitter, y: a.y + (b.y - a.y) * t + (r() - 0.5) * 2 * jitter });
    }
  }
  const l = verts[verts.length - 1];
  out.push({ x: l.x + (r() - 0.5) * jitter, y: l.y + (r() - 0.5) * jitter });
  return out;
}

function ellipseStroke(cx: number, cy: number, rx: number, ry: number, rotDeg = 0, seed = 2, overshoot = 0.06): Pt[] {
  const r = rng(seed);
  const out: Pt[] = [];
  const rot = (rotDeg * Math.PI) / 180;
  const n = 140;
  const start = r() * 2;
  for (let i = 0; i <= n * (1 + overshoot); i++) {
    const t = start + (i / n) * Math.PI * 2;
    const wob = 1 + 0.025 * Math.sin(3 * t + seed) + (r() - 0.5) * 0.02;
    const x = rx * wob * Math.cos(t), y = ry * wob * Math.sin(t);
    out.push({ x: cx + x * Math.cos(rot) - y * Math.sin(rot), y: cy + x * Math.sin(rot) + y * Math.cos(rot) });
  }
  return out;
}

function rotPts(pts: Pt[], c: Pt, deg: number): Pt[] {
  const a = (deg * Math.PI) / 180;
  return pts.map((p) => ({ x: c.x + (p.x - c.x) * Math.cos(a) - (p.y - c.y) * Math.sin(a), y: c.y + (p.x - c.x) * Math.sin(a) + (p.y - c.y) * Math.cos(a) }));
}

function closeLoop(v: Pt[]): Pt[] {
  return [...v, v[0]];
}

describe("recognizeStroke", () => {
  it("circle", () => {
    const r = recognizeStroke(ellipseStroke(300, 300, 80, 76));
    expect(r?.kind).toBe("circle");
    if (r?.kind === "circle") {
      expect(r.cx).toBeCloseTo(300, -1);
      expect(r.rx).toBeGreaterThan(70);
      expect(r.rx).toBeLessThan(90);
    }
  });

  it("axis-aligned ellipse", () => {
    const r = recognizeStroke(ellipseStroke(300, 300, 140, 60));
    expect(r?.kind).toBe("ellipse");
    if (r?.kind === "ellipse") {
      expect(r.rotation).toBe(0);
      expect(r.rx).toBeGreaterThan(r.ry * 1.8);
    }
  });

  it("rotated ellipse", () => {
    const r = recognizeStroke(ellipseStroke(300, 300, 140, 60, 30));
    expect(r?.kind).toBe("ellipse");
    if (r?.kind === "ellipse") expect(Math.abs(r.rotation - 30)).toBeLessThan(6);
  });

  it("square", () => {
    const sq = trace(closeLoop([{ x: 100, y: 100 }, { x: 220, y: 100 }, { x: 220, y: 220 }, { x: 100, y: 220 }]));
    const r = recognizeStroke(sq);
    expect(r?.kind).toBe("square");
    if (r?.kind === "square") {
      expect(r.width).toBeGreaterThan(110);
      expect(r.width).toBeLessThan(130);
      expect(r.rotation).toBe(0);
    }
  });

  it("rectangle", () => {
    const r = recognizeStroke(trace(closeLoop([{ x: 100, y: 100 }, { x: 300, y: 100 }, { x: 300, y: 190 }, { x: 100, y: 190 }]), 5));
    expect(r?.kind).toBe("rectangle");
    if (r?.kind === "rectangle") {
      expect(r.width).toBeGreaterThan(185);
      expect(r.height).toBeGreaterThan(80);
      expect(r.rotation).toBe(0);
    }
  });

  it("rotated rectangle", () => {
    const base = closeLoop([{ x: 100, y: 100 }, { x: 300, y: 100 }, { x: 300, y: 190 }, { x: 100, y: 190 }]);
    const r = recognizeStroke(trace(rotPts(base, { x: 200, y: 145 }, 25), 7));
    expect(r?.kind).toBe("rectangle");
    if (r?.kind === "rectangle") {
      expect(Math.abs(r.rotation - 25)).toBeLessThan(5);
      expect(r.width).toBeGreaterThan(r.height);
    }
  });

  it("triangle", () => {
    const r = recognizeStroke(trace(closeLoop([{ x: 200, y: 80 }, { x: 320, y: 260 }, { x: 80, y: 250 }]), 3));
    expect(r?.kind).toBe("triangle");
    if (r?.kind === "triangle") expect(r.points).toHaveLength(3);
  });

  it("pentagon", () => {
    const v = Array.from({ length: 5 }, (_, i) => {
      const a = -Math.PI / 2 + (i * 2 * Math.PI) / 5;
      return { x: 300 + 100 * Math.cos(a), y: 300 + 100 * Math.sin(a) };
    });
    const r = recognizeStroke(trace(closeLoop(v), 9));
    expect(r?.kind).toBe("polygon");
    if (r?.kind === "polygon") expect(r.points).toHaveLength(5);
  });

  it("straight line snaps to a clean angle", () => {
    // ~2 degrees off horizontal
    const r = recognizeStroke(trace([{ x: 50, y: 50 }, { x: 350, y: 60 }], 4, 1.5));
    expect(r?.kind).toBe("line");
    if (r?.kind === "line") expect(Math.abs(r.from.y - r.to.y)).toBeLessThan(1e-6);
    // 45 degrees (within 4)
    const d = recognizeStroke(trace([{ x: 50, y: 50 }, { x: 250, y: 255 }], 4, 1.5));
    expect(d?.kind).toBe("line");
    if (d?.kind === "line") expect(Math.abs(d.to.x - d.from.x)).toBeCloseTo(Math.abs(d.to.y - d.from.y), 4);
  });

  it("keeps free angles when not near a snap angle", () => {
    const r = recognizeStroke(trace([{ x: 50, y: 50 }, { x: 350, y: 170 }], 4, 1));
    expect(r?.kind).toBe("line");
    if (r?.kind === "line") expect(r.to.y - r.from.y).toBeGreaterThan(100);
  });

  it("3-segment polyline", () => {
    const r = recognizeStroke(trace([{ x: 50, y: 200 }, { x: 150, y: 60 }, { x: 260, y: 220 }, { x: 380, y: 80 }], 6));
    expect(r?.kind).toBe("polyline");
    if (r?.kind === "polyline") expect(r.points).toHaveLength(4);
  });

  it("scribble stays freehand", () => {
    const r = rng(11);
    const pts: Pt[] = [];
    let x = 100, y = 100;
    for (let i = 0; i < 300; i++) {
      x += (r() - 0.5) * 30; y += (r() - 0.5) * 30;
      pts.push({ x, y });
    }
    expect(recognizeStroke(pts)).toBeNull();
    // a zig-zag with many reversals too
    const zz = trace(Array.from({ length: 14 }, (_, i) => ({ x: 100 + (i % 2) * 150, y: 100 + i * 8 })), 3);
    expect(recognizeStroke(zz)).toBeNull();
  });

  it("an open arc stays freehand and tiny strokes are ignored", () => {
    const arc = ellipseStroke(300, 300, 100, 100, 0, 3, 0).filter((_, i) => i < 75);
    expect(recognizeStroke(arc)).toBeNull();
    expect(recognizeStroke([{ x: 0, y: 0 }, { x: 2, y: 1 }, { x: 3, y: 3 }])).toBeNull();
  });
});

describe("transformRecognized / smoothStroke", () => {
  it("scales and rotates around the centre", () => {
    const r = transformRecognized({ kind: "rectangle", cx: 10, cy: 10, width: 20, height: 10, rotation: 0 }, 2, 15);
    expect(r).toMatchObject({ cx: 10, cy: 10, width: 40, height: 20, rotation: 15 });
    const l = transformRecognized({ kind: "line", from: { x: 0, y: 0 }, to: { x: 10, y: 0 } }, 2, 90);
    if (l.kind === "line") {
      expect(l.from.x).toBeCloseTo(5, 6);
      expect(l.from.y).toBeCloseTo(-10, 6);
      expect(l.to.y).toBeCloseTo(10, 6);
    }
  });

  it("smoothing keeps the end points and thins the stroke", () => {
    const pts = Array.from({ length: 400 }, (_, i) => ({ x: i * 0.1, y: Math.sin(i / 10) * 5 }));
    const s = smoothStroke(pts);
    expect(s[0]).toEqual(pts[0]);
    expect(s[s.length - 1]).toEqual(pts[pts.length - 1]);
    expect(s.length).toBeLessThan(pts.length);
  });
});

describe("robustness across tremor seeds", () => {
  const seeds = Array.from({ length: 12 }, (_, i) => i + 1);
  it("circles, squares and ellipses are stable", () => {
    for (const s of seeds) {
      expect(recognizeStroke(ellipseStroke(250, 250, 90, 90, 0, s))?.kind, `circle ${s}`).toBe("circle");
      expect(recognizeStroke(ellipseStroke(250, 250, 150, 70, 0, s))?.kind, `ellipse ${s}`).toBe("ellipse");
      expect(recognizeStroke(trace(closeLoop([{ x: 100, y: 100 }, { x: 220, y: 100 }, { x: 220, y: 220 }, { x: 100, y: 220 }]), s))?.kind, `square ${s}`).toBe("square");
      expect(recognizeStroke(trace(closeLoop([{ x: 100, y: 100 }, { x: 320, y: 100 }, { x: 320, y: 190 }, { x: 100, y: 190 }]), s))?.kind, `rect ${s}`).toBe("rectangle");
    }
  });
});
