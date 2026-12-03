// An independent oracle for the triangle/triangle predicates the Master Mold preflight stands on (trianglesIntersect, classifyTriangleContact).
//
// The oracle does not use them and shares nothing with them: it works in exact integer arithmetic on triangles whose corners are integers, finds the whole intersection
// of the two closed triangles (empty, a point, a segment of positive length, or a region of positive area) and whether each triangle has corners strictly on both sides of
// the other's plane, and from those gives the contact class the documentation of the predicates promises:
//
//   None      the closed triangles have no point in common
//   Coplanar  the triangles lie in one plane and share a region of positive area (two sheets on each other)
//   Cross     the triangles are not coplanar, each has corners strictly on both sides of the other's plane, and they meet
//   Touch     they meet, and are neither of those (an edge or corner of one rests on the other, nothing passing through)
//
// What is pinned, and what is not. Wherever the closed triangles meet in a segment of positive length or in a region of positive area, the predicates must give the
// oracle's class exactly: that covers every real crossing and every sheet lying on another. Where they meet in ONE point (a corner on a corner, an edge, a face; two edges
// crossing) the predicates follow three-mesh-bvh's tolerance rules, which are not exact at a point: most such pairs are reported (as Touch, or as Cross when both
// triangles straddle the other's plane) and some are missed. That is recorded, and the test only requires that such a contact is never taken for a sheet on a sheet.
// A point contact cannot make a closed surface pass through itself, and exact point contacts do not occur in float32 geometry that has been moved or rotated.

#include <QtTest>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

#include "master/TriangleIntersection.h"

using namespace craft;

namespace {

using i64 = std::int64_t;
struct I3 {
  i64 x = 0, y = 0, z = 0;
};
struct ITri {
  I3 p[3];
};

I3 sub(const I3& a, const I3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
I3 cross(const I3& a, const I3& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
i64 dot(const I3& a, const I3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
int sign(i64 v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); }

/// A rational number with a positive denominator.
struct Q {
  i64 n = 0, d = 1;
};
bool less(const Q& a, const Q& b) { return a.n * b.d < b.n * a.d; }
bool equal(const Q& a, const Q& b) { return a.n * b.d == b.n * a.d; }

enum class Set { Empty, Point, Segment, Area };
enum class Kind { None, Touch, Cross, Coplanar };

struct Truth {
  Set set = Set::Empty;
  bool coplanar = false;
  bool straddleA = false, straddleB = false;
};

bool degenerate(const ITri& t) {
  const I3 n = cross(sub(t.p[1], t.p[0]), sub(t.p[2], t.p[0]));
  return n.x == 0 && n.y == 0 && n.z == 0;
}

/// The part of triangle `t` that lies in the plane of `other`, as the range of positions along `dir` (a direction in that plane). Empty when it misses the plane.
bool rangeInPlane(const ITri& t, const ITri& other, const I3& dir, Q& lo, Q& hi) {
  const I3 n = cross(sub(other.p[1], other.p[0]), sub(other.p[2], other.p[0]));
  i64 s[3];
  for (int i = 0; i < 3; ++i) s[i] = dot(n, sub(t.p[i], other.p[0]));
  bool any = false;
  const auto add = [&](const Q& q) {
    if (!any) lo = hi = q, any = true;
    else {
      if (less(q, lo)) lo = q;
      if (less(hi, q)) hi = q;
    }
  };
  for (int i = 0; i < 3; ++i) {
    const int j = (i + 1) % 3;
    if (s[i] == 0) add({dot(dir, t.p[i]), 1});
    if ((s[i] > 0 && s[j] < 0) || (s[i] < 0 && s[j] > 0)) {
      // the point where the edge i-j crosses the plane: (p_i * s_j - p_j * s_i) / (s_j - s_i)
      i64 num = dot(dir, t.p[i]) * s[j] - dot(dir, t.p[j]) * s[i], den = s[j] - s[i];
      if (den < 0) num = -num, den = -den;
      add({num, den});
    }
  }
  return any;
}

Truth truthOf(const ITri& A, const ITri& B) {
  Truth r;
  const I3 nA = cross(sub(A.p[1], A.p[0]), sub(A.p[2], A.p[0])), nB = cross(sub(B.p[1], B.p[0]), sub(B.p[2], B.p[0]));
  int sBofA[3], sAofB[3];  // sides of B's corners about A's plane, and of A's about B's
  for (int i = 0; i < 3; ++i) {
    sBofA[i] = sign(dot(nA, sub(B.p[i], A.p[0])));
    sAofB[i] = sign(dot(nB, sub(A.p[i], B.p[0])));
  }
  const auto straddles = [](const int s[3]) {
    bool plus = false, minus = false;
    for (int i = 0; i < 3; ++i) plus = plus || s[i] > 0, minus = minus || s[i] < 0;
    return plus && minus;
  };
  r.straddleA = straddles(sAofB);
  r.straddleB = straddles(sBofA);
  r.coplanar = sBofA[0] == 0 && sBofA[1] == 0 && sBofA[2] == 0;
  if (r.coplanar) {
    // Drop the axis along which A's normal is largest: the projection is exact and keeps every incidence.
    const i64 ax = std::llabs(nA.x), ay = std::llabs(nA.y), az = std::llabs(nA.z);
    const int drop = (ax >= ay && ax >= az) ? 0 : (ay >= az ? 1 : 2);
    const auto flat = [&](const I3& p) -> std::pair<i64, i64> { return drop == 0 ? std::pair<i64, i64>{p.y, p.z} : (drop == 1 ? std::pair<i64, i64>{p.x, p.z} : std::pair<i64, i64>{p.x, p.y}); };
    bool separatedStrictly = false, separatedWeakly = false;
    for (const ITri* t : {&A, &B})
      for (int i = 0; i < 3; ++i) {
        const auto e0 = flat(t->p[i]), e1 = flat(t->p[(i + 1) % 3]);
        const i64 nx = -(e1.second - e0.second), ny = e1.first - e0.first;  // a normal of the edge
        i64 aLo = INT64_MAX, aHi = INT64_MIN, bLo = INT64_MAX, bHi = INT64_MIN;
        for (int k = 0; k < 3; ++k) {
          const auto pa = flat(A.p[k]), pb = flat(B.p[k]);
          const i64 va = nx * pa.first + ny * pa.second, vb = nx * pb.first + ny * pb.second;
          aLo = std::min(aLo, va), aHi = std::max(aHi, va), bLo = std::min(bLo, vb), bHi = std::max(bHi, vb);
        }
        if (aHi < bLo || bHi < aLo) separatedStrictly = true;
        if (aHi <= bLo || bHi <= aLo) separatedWeakly = true;
      }
    if (separatedStrictly) {
      r.set = Set::Empty;
    } else if (separatedWeakly) {
      // They meet and share no area: along a stretch of positive length when an edge of one lies along an edge of the other, else in one point.
      r.set = Set::Point;
      for (int i = 0; i < 3 && r.set == Set::Point; ++i)
        for (int j = 0; j < 3 && r.set == Set::Point; ++j) {
          const I3 a0 = A.p[i], a1 = A.p[(i + 1) % 3], b0 = B.p[j], b1 = B.p[(j + 1) % 3];
          const I3 ea = sub(a1, a0);
          const I3 c1 = cross(ea, sub(b0, a0)), c2 = cross(ea, sub(b1, a0));
          if (!(c1.x == 0 && c1.y == 0 && c1.z == 0 && c2.x == 0 && c2.y == 0 && c2.z == 0)) continue;  // not on one line
          const i64 t0 = dot(ea, sub(b0, a0)), t1 = dot(ea, sub(b1, a0)), len = dot(ea, ea);
          const i64 lo = std::max<i64>(0, std::min(t0, t1)), hi = std::min<i64>(len, std::max(t0, t1));
          if (hi > lo) r.set = Set::Segment;
        }
    } else {
      r.set = Set::Area;
    }
    return r;
  }
  // Not coplanar: both triangles meet the line where the planes cross in a range of positions along it; the triangles meet where the two ranges do.
  const I3 dir = cross(nA, nB);
  Q aLo, aHi, bLo, bHi;
  if (!rangeInPlane(A, B, dir, aLo, aHi) || !rangeInPlane(B, A, dir, bLo, bHi)) return r;
  const Q lo = less(aLo, bLo) ? bLo : aLo, hi = less(aHi, bHi) ? aHi : bHi;
  if (less(hi, lo)) return r;
  r.set = equal(lo, hi) ? Set::Point : Set::Segment;
  return r;
}

Kind kindOf(const Truth& t) {
  if (t.set == Set::Empty) return Kind::None;
  if (t.coplanar) return t.set == Set::Area ? Kind::Coplanar : Kind::Touch;
  if (t.straddleA && t.straddleB) return Kind::Cross;
  return Kind::Touch;
}

Kind kindOf(TriangleContact c) {
  switch (c) {
    case TriangleContact::None: return Kind::None;
    case TriangleContact::Touch: return Kind::Touch;
    case TriangleContact::Cross: return Kind::Cross;
    case TriangleContact::Coplanar: return Kind::Coplanar;
  }
  return Kind::None;
}

const char* name(Kind k) {
  switch (k) {
    case Kind::None: return "None";
    case Kind::Touch: return "Touch";
    case Kind::Cross: return "Cross";
    case Kind::Coplanar: return "Coplanar";
  }
  return "?";
}

IntersectTriangle asDoubles(const ITri& t, double scale = 1.0) {
  const auto v = [&](const I3& p) { return TriVec{p.x * scale, p.y * scale, p.z * scale}; };
  return {v(t.p[0]), v(t.p[1]), v(t.p[2])};
}

struct Random {
  std::uint64_t s = 0x9E3779B97F4A7C15ull;
  std::uint32_t next() {
    s = s * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<std::uint32_t>(s >> 33);
  }
  i64 range(i64 n) { return static_cast<i64>(next() % static_cast<std::uint32_t>(n)); }
};

}  // namespace

class TstTriangleOracle : public QObject {
  Q_OBJECT

 private slots:
  void theOracleAgreesWithItselfOnLabelledPairs() {
    // The oracle is tested first, on pairs whose class is known from the picture and not from any code.
    const auto T = [](i64 a, i64 b, i64 c, i64 d, i64 e, i64 f, i64 g, i64 h, i64 i) { return ITri{{{a, b, c}, {d, e, f}, {g, h, i}}}; };
    const ITri flatSheet = T(0, 0, 0, 4, 0, 0, 0, 4, 0);  // in the plane z = 0
    struct Case {
      const char* what;
      ITri other;
      Kind expected;
    };
    const Case cases[] = {
        {"far above", T(0, 0, 3, 4, 0, 3, 0, 4, 3), Kind::None},
        {"a corner resting on the sheet", T(1, 1, 0, 1, 1, 3, 2, 1, 3), Kind::Touch},
        {"an edge resting on the sheet", T(1, 1, 0, 2, 1, 0, 1, 1, 3), Kind::Touch},
        {"a blade standing across the sheet", T(1, 1, -1, 1, 1, 2, 2, 2, 2), Kind::Cross},
        {"a blade through the sheet's edge only at a corner of the blade", T(4, 0, 1, 5, 0, -1, 6, 0, 1), Kind::None},
        {"lying on the sheet, overlapping", T(1, 1, 0, 3, 1, 0, 1, 3, 0), Kind::Coplanar},
        {"lying in its plane, sharing only an edge", T(4, 0, 0, 0, 4, 0, 4, 4, 0), Kind::Touch},
        {"lying in its plane, sharing only a corner", T(2, 2, 0, 4, 4, 0, 2, 4, 0), Kind::Touch},
        {"lying in its plane, apart", T(5, 5, 0, 7, 5, 0, 5, 7, 0), Kind::None},
    };
    for (const Case& c : cases) {
      const Truth t = truthOf(flatSheet, c.other);
      QVERIFY2(kindOf(t) == c.expected, (std::string(c.what) + ": the oracle says " + name(kindOf(t))).c_str());
      const Truth u = truthOf(c.other, flatSheet);  // and in the other order
      QVERIFY2(kindOf(u) == c.expected, (std::string(c.what) + " (swapped): the oracle says " + name(kindOf(u))).c_str());
    }
  }

  void theTrianglePredicatesAgreeWithTheOracleOnEveryLabelledPairAtEveryScale() {
    // The same pairs, given to the predicates in double precision, at 0.01, 1 and 1000 times the size and tilted: the class does not depend on size or turn.
    const auto T = [](i64 a, i64 b, i64 c, i64 d, i64 e, i64 f, i64 g, i64 h, i64 i) { return ITri{{{a, b, c}, {d, e, f}, {g, h, i}}}; };
    const ITri flatSheet = T(0, 0, 0, 4, 0, 0, 0, 4, 0);
    const std::pair<ITri, Kind> cases[] = {
        {T(0, 0, 3, 4, 0, 3, 0, 4, 3), Kind::None},   {T(1, 1, -1, 1, 1, 2, 2, 2, 2), Kind::Cross}, {T(1, 1, 0, 3, 1, 0, 1, 3, 0), Kind::Coplanar},
        {T(5, 5, 0, 7, 5, 0, 5, 7, 0), Kind::None}};
    // Pairs that rest on each other exactly (an edge along an edge, an edge along a face) keep that only while the coordinates are exact: they are tried untilted at the
    // sizes that are whole numbers, and not tilted or at 0.01.
    const std::pair<ITri, Kind> resting[] = {{T(1, 1, 0, 2, 1, 0, 1, 1, 3), Kind::Touch}, {T(4, 0, 0, 0, 4, 0, 4, 4, 0), Kind::Touch}};
    for (const double scale : {1.0, 1000.0})
      for (const auto& [other, expected] : resting) {
        QCOMPARE(kindOf(truthOf(flatSheet, other)), expected);
        const Kind got = kindOf(classifyTriangleContact(asDoubles(flatSheet, scale), asDoubles(other, scale), 0));
        QVERIFY2(got == expected, (std::string("scale ") + std::to_string(scale) + ": " + name(got) + " for a pair labelled " + name(expected)).c_str());
      }
    for (const double scale : {0.01, 1.0, 1000.0})
      for (const bool tilted : {false, true}) {
        const auto place = [&](const I3& i) {
          TriVec q{i.x * scale, i.y * scale, i.z * scale};
          if (!tilted) return q;
          const double a = 0.7, b = 1.1;
          q = {std::cos(a) * q.x - std::sin(a) * q.y, std::sin(a) * q.x + std::cos(a) * q.y, q.z};
          q = {q.x, std::cos(b) * q.y - std::sin(b) * q.z, std::sin(b) * q.y + std::cos(b) * q.z};
          return TriVec{q.x + 37 * scale, q.y - 21 * scale, q.z + 13 * scale};
        };
        const auto tri = [&](const ITri& t) { return IntersectTriangle{place(t.p[0]), place(t.p[1]), place(t.p[2])}; };
        const double tolerance = 2e-7 * 60 * scale;  // as the preflight scales it
        for (const auto& [other, expected] : cases) {
          QCOMPARE(kindOf(truthOf(flatSheet, other)), expected);  // the oracle, again, as the label
          const Kind got = kindOf(classifyTriangleContact(tri(flatSheet), tri(other), tolerance));
          QVERIFY2(got == expected, (std::string("scale ") + std::to_string(scale) + (tilted ? " tilted: " : ": ") + name(got) + " for a pair labelled " + name(expected)).c_str());
        }
      }
  }

  void theTrianglePredicatesAgreeWithTheOracleOnEveryPairOfTrianglesOnASmallGrid() {
    // Triangles with corners on the integers 0..3 meet in every degenerate way there is (shared corners, an edge on an edge, a corner on an edge, all in one plane).
    // The oracle and the predicates, in the same exact arithmetic (small integers are exact in double precision), must give one answer for each pair: 150,000 of them.
    Random rng;
    std::map<std::string, int> counts, disagreements, pointOutcome;
    std::map<std::string, std::string> example;
    int pairs = 0;
    // With CRAFT_ORACLE_DUMP=<file> the oracle's empty / not empty verdict for every pair is written out, to be compared with a second exact implementation in another
    // language (scripts/native/triangle_oracle_crosscheck.py): an oracle checked only by code that shares its author's reading of the geometry is not independent enough.
    std::FILE* dump = nullptr;
    if (const char* path = std::getenv("CRAFT_ORACLE_DUMP")) dump = std::fopen(path, "w");
    while (pairs < 150000) {
      ITri a, b;
      for (ITri* t : {&a, &b})
        for (int i = 0; i < 3; ++i) t->p[i] = {rng.range(4), rng.range(4), rng.range(4)};
      if (degenerate(a) || degenerate(b)) continue;
      ++pairs;
      const Truth truth = truthOf(a, b);
      if (dump) std::fprintf(dump, "%d %d\n", pairs, truth.set == Set::Empty ? 0 : 1);  // for scripts/native/triangle_oracle_crosscheck.py
      const Kind expected = kindOf(truth);
      const IntersectTriangle fa = asDoubles(a), fb = asDoubles(b);
      const Kind got = kindOf(classifyTriangleContact(fa, fb, 0));
      const bool intersects = trianglesIntersect(fa, fb, 0);
      const std::string cls = std::string(name(expected)) + (truth.set == Set::Segment ? "/segment" : (truth.set == Set::Point ? "/point" : ""));
      ++counts[cls];
      if (truth.set == Set::Point) {  // one point: recorded, and never a sheet on a sheet
        ++pointOutcome[std::string("oracle: a point (") + (truth.straddleA && truth.straddleB && !truth.coplanar ? "both straddle" : "not both") + "), predicates: " + name(got)];
        if (got == Kind::Coplanar) ++disagreements["a point contact taken for a sheet on a sheet"];
        continue;
      }
      if (got != expected || intersects != (expected != Kind::None)) {
        const std::string key = cls + " -> classify " + name(got) + ", intersect " + (intersects ? "yes" : "no");
        ++disagreements[key];
        if (!example.count(key)) {
          char buf[256];
          std::snprintf(buf, sizeof buf, "A (%lld %lld %lld)(%lld %lld %lld)(%lld %lld %lld)  B (%lld %lld %lld)(%lld %lld %lld)(%lld %lld %lld)", (long long)a.p[0].x, (long long)a.p[0].y, (long long)a.p[0].z,
                        (long long)a.p[1].x, (long long)a.p[1].y, (long long)a.p[1].z, (long long)a.p[2].x, (long long)a.p[2].y, (long long)a.p[2].z, (long long)b.p[0].x, (long long)b.p[0].y,
                        (long long)b.p[0].z, (long long)b.p[1].x, (long long)b.p[1].y, (long long)b.p[1].z, (long long)b.p[2].x, (long long)b.p[2].y, (long long)b.p[2].z);
          example[key] = buf;
        }
      }
    }
    if (dump) std::fclose(dump);
    for (const auto& [cls, n] : counts) qInfo("oracle class %-18s %6d pairs", cls.c_str(), n);
    for (const auto& [what, n] : pointOutcome) qInfo("point contact: %-70s %6d pairs", what.c_str(), n);
    for (const auto& [key, n] : disagreements) qInfo("DISAGREE %-60s %6d  e.g. %s", key.c_str(), n, example[key].c_str());
    QVERIFY2(disagreements.empty(), "the predicates and the oracle disagree (see the lines above)");
  }
};

QTEST_APPLESS_MAIN(TstTriangleOracle)
#include "tst_triangle_oracle.moc"
