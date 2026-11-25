// Independent self-intersection oracle for a binary STL (development tool, run with: node selfintersection_oracle.mjs model.stl).
// Exact BigInt orientation predicates on the float32 coordinates (a double filter first), no tolerance, no vertex weld, adjacent triangles included. It shares no
// code and no algorithm with the C++ preflight in native/core/master/MasterPlanning.cpp (double-precision interval test, welded vertex-sharing skip, plane
// tolerance), so the two can be compared. It reports pair classes (proper crossing, coplanar overlap, touch, none), unique offending triangles, and how many
// proper crossings are deeper than 0.1 um, 1 um, 10 um and 0.1 mm.
import fs from "node:fs";
const file = process.argv[2];
const buf = fs.readFileSync(file);
const n = buf.readUInt32LE(80);
const F = new Float32Array(n * 9);
for (let t = 0; t < n; t++) for (let k = 0; k < 9; k++) F[t * 9 + k] = buf.readFloatLE(84 + t * 50 + 12 + k * 4);
const SC = 2 ** 64;
const big = (f) => BigInt(Math.round(f * SC));
const BX = new Array(n);
const exact = (t) => BX[t] || (BX[t] = Array.from({ length: 9 }, (_, k) => big(F[t * 9 + k])));
const P = (t, i) => [F[t * 9 + i * 3], F[t * 9 + i * 3 + 1], F[t * 9 + i * 3 + 2]];
const E = (t, i) => { const e = exact(t); return [e[i * 3], e[i * 3 + 1], e[i * 3 + 2]]; };
const sgn = (x) => (x > 0n ? 1 : x < 0n ? -1 : 0);
// sign of det[a-d, b-d, c-d]: a double filter, and the exact BigInt value when the filter cannot decide
function orient(pa, pb, pc, pd, ea, eb, ec, ed) {
  const ax = pa[0] - pd[0], ay = pa[1] - pd[1], az = pa[2] - pd[2], bx = pb[0] - pd[0], by = pb[1] - pd[1], bz = pb[2] - pd[2], cx = pc[0] - pd[0], cy = pc[1] - pd[1], cz = pc[2] - pd[2];
  const det = ax * (by * cz - bz * cy) - ay * (bx * cz - bz * cx) + az * (bx * cy - by * cx);
  const perm = Math.abs(ax) * (Math.abs(by * cz) + Math.abs(bz * cy)) + Math.abs(ay) * (Math.abs(bx * cz) + Math.abs(bz * cx)) + Math.abs(az) * (Math.abs(bx * cy) + Math.abs(by * cx));
  if (Math.abs(det) > 1e-14 * perm) return det > 0 ? 1 : -1;
  const a = ea(), b = eb(), c = ec(), d = ed();
  const Ax = a[0] - d[0], Ay = a[1] - d[1], Az = a[2] - d[2], Bx = b[0] - d[0], By = b[1] - d[1], Bz = b[2] - d[2], Cx = c[0] - d[0], Cy = c[1] - d[1], Cz = c[2] - d[2];
  return sgn(Ax * (By * Cz - Bz * Cy) - Ay * (Bx * Cz - Bz * Cx) + Az * (Bx * Cy - By * Cx));
}
const o3 = (ta, ia, tb, ib, tc, ic, td, id) => orient(P(ta, ia), P(tb, ib), P(tc, ic), P(td, id), () => E(ta, ia), () => E(tb, ib), () => E(tc, ic), () => E(td, id));
function o2(ta, ia, tb, ib, tc, ic, drop) {
  const u = [0, 1, 2].filter((x) => x !== drop);
  const a = E(ta, ia), b = E(tb, ib), c = E(tc, ic);
  return sgn((b[u[0]] - a[u[0]]) * (c[u[1]] - a[u[1]]) - (b[u[1]] - a[u[1]]) * (c[u[0]] - a[u[0]]));
}
function sameVertex(ta, ia, tb, ib) { for (let k = 0; k < 3; k++) if (F[ta * 9 + ia * 3 + k] !== F[tb * 9 + ib * 3 + k]) return false; return true; }
// the edge (i,j) of triangle t1 against triangle t2: "pierce" (strictly through the interior), "touch" (on the boundary), or null
function segTri(t1, i, j, t2) {
  const sp = o3(t2, 0, t2, 1, t2, 2, t1, i), sq = o3(t2, 0, t2, 1, t2, 2, t1, j);
  if (sp === 0 && sq === 0) return null;
  if (sp * sq > 0) return null;
  const t = [o3(t1, i, t1, j, t2, 0, t2, 1), o3(t1, i, t1, j, t2, 1, t2, 2), o3(t1, i, t1, j, t2, 2, t2, 0)];
  if (t.some((x) => x > 0) && t.some((x) => x < 0)) return null;
  return sp * sq < 0 && t.every((x) => x !== 0) ? "pierce" : "touch";
}
function area(t) { const a = P(t, 0), b = P(t, 1), c = P(t, 2); const u = [b[0] - a[0], b[1] - a[1], b[2] - a[2]], v = [c[0] - a[0], c[1] - a[1], c[2] - a[2]]; return Math.hypot(u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]) / 2; }
function classify(ta, tb) {
  const sB = [0, 1, 2].map((i) => o3(ta, 0, ta, 1, ta, 2, tb, i)), sA = [0, 1, 2].map((i) => o3(tb, 0, tb, 1, tb, 2, ta, i));
  if (sB.every((x) => x > 0) || sB.every((x) => x < 0) || sA.every((x) => x > 0) || sA.every((x) => x < 0)) return "none";
  if (sB.every((x) => x === 0)) {
    const a = P(ta, 0), b = P(ta, 1), c = P(ta, 2);
    const nrm = [Math.abs((b[1] - a[1]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[1] - a[1])), Math.abs((b[2] - a[2]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[2] - a[2])), Math.abs((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]))];
    const drop = nrm.indexOf(Math.max(...nrm));
    for (let i = 0; i < 3; i++) for (let k = 0; k < 3; k++) {
      const j = (i + 1) % 3, l = (k + 1) % 3;
      const a1 = o2(ta, i, ta, j, tb, k, drop), a2 = o2(ta, i, ta, j, tb, l, drop), b1 = o2(tb, k, tb, l, ta, i, drop), b2 = o2(tb, k, tb, l, ta, j, drop);
      if (a1 * a2 < 0 && b1 * b2 < 0) return "coplanar-overlap";
    }
    const inside = (tp, ip, tq) => { const s = [0, 1, 2].map((e) => o2(tq, e, tq, (e + 1) % 3, tp, ip, drop)); return s.every((x) => x > 0) || s.every((x) => x < 0); };
    for (let i = 0; i < 3; i++) if (inside(ta, i, tb) || inside(tb, i, ta)) return "coplanar-overlap";
    let same = 0; for (let i = 0; i < 3; i++) for (let k = 0; k < 3; k++) if (sameVertex(ta, i, tb, k)) { same++; break; }
    if (same === 3) return "coplanar-overlap";
    return "touch";
  }
  let touch = false;
  for (const [t1, t2] of [[ta, tb], [tb, ta]]) for (let i = 0; i < 3; i++) { const r = segTri(t1, i, (i + 1) % 3, t2); if (r === "pierce") return "cross"; if (r === "touch") touch = true; }
  return touch ? "touch" : "none";
}
const lo = new Float64Array(n * 3), hi = new Float64Array(n * 3); let mean = 0;
const gmin = [1e30, 1e30, 1e30];
for (let t = 0; t < n; t++) for (let a = 0; a < 3; a++) { const v = [F[t * 9 + a], F[t * 9 + 3 + a], F[t * 9 + 6 + a]]; lo[t * 3 + a] = Math.min(...v); hi[t * 3 + a] = Math.max(...v); mean += (hi[t * 3 + a] - lo[t * 3 + a]) / 3 / n; gmin[a] = Math.min(gmin[a], lo[t * 3 + a]); }
const cell = Math.max(mean * 2, 1e-6), cof = (v, a) => Math.floor((v - gmin[a]) / cell);
const grid = new Map(), bigTris = [];
const keyS = (x, y, z) => `${x},${y},${z}`;
for (let t = 0; t < n; t++) {
  const c0 = [0, 1, 2].map((a) => cof(lo[t * 3 + a], a)), c1 = [0, 1, 2].map((a) => cof(hi[t * 3 + a] + 1e-9, a));
  if ((c1[0] - c0[0] + 1) * (c1[1] - c0[1] + 1) * (c1[2] - c0[2] + 1) > 4096) { bigTris.push(t); continue; }
  for (let x = c0[0]; x <= c1[0]; x++) for (let y = c0[1]; y <= c1[1]; y++) for (let z = c0[2]; z <= c1[2]; z++) { const k = keyS(x, y, z); let l = grid.get(k); if (!l) grid.set(k, (l = [])); l.push(t); }
}
const trisByDepth = { 1e-4: new Set(), 1e-3: new Set(), 1e-2: new Set(), 1e-1: new Set() };
const planeDist = (t, q) => { const a = P(t, 0), b = P(t, 1), c = P(t, 2), p = P(q, 0); const u = [b[0]-a[0], b[1]-a[1], b[2]-a[2]], v = [c[0]-a[0], c[1]-a[1], c[2]-a[2]]; const nx = u[1]*v[2]-u[2]*v[1], ny = u[2]*v[0]-u[0]*v[2], nz = u[0]*v[1]-u[1]*v[0]; const l = Math.hypot(nx, ny, nz) || 1; return [0,1,2].map((i) => { const w = P(q, i); return ((w[0]-a[0])*nx + (w[1]-a[1])*ny + (w[2]-a[2])*nz) / l; }); };
const depthOf = (a, b) => { let best = 0; for (const [x, y] of [[a, b], [b, a]]) { const d = planeDist(x, y); const pos = Math.max(0, ...d), neg = Math.max(0, ...d.map((v) => -v)); best = Math.max(best, Math.min(pos, neg)); } return best; };
const stats = { pairs: 0, none: 0, touch: 0, cross: 0, "coplanar-overlap": 0 };
const crossTris = new Set(), overlapTris = new Set(), touchTris = new Set(); const examples = [];
const boxesOverlap = (a, b) => { for (let k = 0; k < 3; k++) if (lo[a * 3 + k] > hi[b * 3 + k] || lo[b * 3 + k] > hi[a * 3 + k]) return false; return true; };
const sharedCount = (a, b) => { let s = 0; for (let i = 0; i < 3; i++) for (let k = 0; k < 3; k++) if (sameVertex(a, i, b, k)) { s++; break; } return s; };
const test = (a, b) => {
  if (!boxesOverlap(a, b)) return;
  stats.pairs++;
  const r = classify(a, b);
  stats[r]++;
  if (r === "touch") { touchTris.add(a); touchTris.add(b); return; }
  if (r === "none") return;
  if (r === "cross") { crossTris.add(a); crossTris.add(b); const d = depthOf(a, b); for (const th of [1e-4, 1e-3, 1e-2, 1e-1]) if (d > th) { trisByDepth[th].add(a); trisByDepth[th].add(b); } examples.length < 6 && (examples.depthSeen = (examples.depthSeen || 0) + 0); } else { overlapTris.add(a); overlapTris.add(b); }
  if (examples.length < 6) examples.push({ r, a, b, sharedVertices: sharedCount(a, b), A: [P(a, 0), P(a, 1), P(a, 2)], B: [P(b, 0), P(b, 1), P(b, 2)] });
};
for (const [k, list] of grid) {
  const [cx, cy, cz] = k.split(",").map(Number);
  for (let i = 0; i < list.length; i++) for (let j = i + 1; j < list.length; j++) {
    const a = list[i], b = list[j];
    const mx = [0, 1, 2].map((q) => cof(Math.max(lo[a * 3 + q], lo[b * 3 + q]), q));
    if (mx[0] !== cx || mx[1] !== cy || mx[2] !== cz) continue;
    test(a, b);
  }
}
const bigSet = new Set(bigTris);
for (const a of bigTris) for (let b = 0; b < n; b++) if (a !== b && !(bigSet.has(b) && b < a)) test(a, b);
const offending = new Set([...crossTris, ...overlapTris]);
const degenerate = []; for (let t = 0; t < n; t++) if (!(area(t) > 0)) degenerate.push(t);
console.log(JSON.stringify({
  file, triangles: n, pairsWithOverlappingBoxesClassifiedExactly: stats.pairs,
  pairClasses: { cross: stats.cross, coplanarOverlap: stats["coplanar-overlap"], touch: stats.touch, none: stats.none },
  uniqueTrianglesInAProperCrossing: crossTris.size, uniqueTrianglesInACoplanarOverlap: overlapTris.size, uniqueOffendingTriangles: offending.size,
  uniqueTrianglesOnlyTouching: [...touchTris].filter((t) => !offending.has(t)).length, degenerateTriangles: degenerate.length,
}, null, 1));
console.log("unique triangles in a proper crossing deeper than: " + JSON.stringify(Object.fromEntries(Object.entries(trisByDepth).map(([k, v]) => [k + " mm", v.size]))));
console.log("examples:", JSON.stringify(examples.slice(0, 3)));
