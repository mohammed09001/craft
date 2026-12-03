// The shared triangle tree (geometry/TriangleTree.h): box, nearest and ray queries checked against brute force and against cases whose answers are known from the picture;
// the double and single precision forms agree; many threads read it at once; a checkpoint that throws stops the build; and it holds no copy of the mesh.

#include <QtTest>

#include <atomic>
#include <cmath>
#include <set>
#include <thread>

#include "geometry/TriangleTree.h"

using namespace craft;

namespace {

struct Mesh {
  std::vector<double> positions;
  std::vector<std::uint32_t> indices;
  std::size_t count() const { return indices.size() / 3; }
};

/// The unit cube with corners 0 and 1, two triangles to a face, outward winding.
Mesh cube() {
  Mesh m;
  m.positions = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 0, 1, 1, 0, 1, 1, 1, 1, 0, 1, 1};
  m.indices = {0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4, 2, 3, 7, 2, 7, 6, 1, 2, 6, 1, 6, 5, 3, 0, 4, 3, 4, 7};
  return m;
}

struct Random {
  std::uint64_t s = 0x9E3779B97F4A7C15ull;
  double next() {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return static_cast<double>(s >> 11) / 9007199254740992.0;
  }
};

/// A soup of triangles of very mixed sizes: mostly small, some long and thin, a few that cover most of the space; corners on whole numbers now and then so that boxes touch.
Mesh soup(std::size_t triangles, std::uint64_t seed) {
  Random rng;
  rng.s ^= seed;
  Mesh m;
  for (std::size_t t = 0; t < triangles; ++t) {
    const double size = t % 97 == 0 ? 60 : (t % 13 == 0 ? 25 : 2.5);
    const double base[3] = {100 * rng.next(), 100 * rng.next(), 100 * rng.next()};
    for (int k = 0; k < 3; ++k)
      for (int a = 0; a < 3; ++a) {
        double v = base[a] + size * (rng.next() - 0.5) * (t % 13 == 0 && a == 1 ? 0.05 : 1.0);
        if (t % 5 == 0) v = std::round(v);
        m.positions.push_back(v);
      }
    for (int k = 0; k < 3; ++k) m.indices.push_back(static_cast<std::uint32_t>(3 * t + static_cast<std::size_t>(k)));
  }
  return m;
}

using trianglegeometry::V;
std::array<V, 3> cornersOf(const Mesh& m, std::size_t t) {
  std::array<V, 3> c;
  for (std::size_t k = 0; k < 3; ++k)
    for (std::size_t a = 0; a < 3; ++a) c[k][a] = m.positions[3 * m.indices[3 * t + k] + a];
  return c;
}
AlignedBox boxOfTriangle(const Mesh& m, std::size_t t) {
  const auto c = cornersOf(m, t);
  AlignedBox b;
  for (std::size_t a = 0; a < 3; ++a) {
    b.lo[a] = std::min({c[0][a], c[1][a], c[2][a]});
    b.hi[a] = std::max({c[0][a], c[1][a], c[2][a]});
  }
  return b;
}

}  // namespace

class TstTriangleTree : public QObject {
  Q_OBJECT

 private slots:
  void aCubeAnswersWhatCanBeReadOffThePicture() {
    const Mesh m = cube();
    const TriangleTree<double> tree(m.positions.data(), m.indices.data(), m.count());
    QCOMPARE(tree.triangleCount(), std::size_t{12});
    QCOMPARE(tree.bounds().lo[0], 0.0);
    QCOMPARE(tree.bounds().hi[2], 1.0);
    // Nearest: a point 2 mm in front of a face is 2 mm away, on that face; a point inside is the distance to the nearest face; a corner point is 0.
    const auto front = tree.nearest({0.4, 0.3, 3.0});
    QCOMPARE(front.distanceSquared, 4.0);
    QCOMPARE(front.point[2], 1.0);
    QCOMPARE(tree.nearest({0.5, 0.5, 0.45}).distanceSquared, 0.45 * 0.45);
    QCOMPARE(tree.nearest({1, 1, 1}).distanceSquared, 0.0);
    QCOMPARE(tree.nearest({2, 2, 2}).distanceSquared, 3.0);  // the far corner
    // A bound: nothing is nearer than 1.5 to a point 2 away, and the answer says so.
    const auto none = tree.nearest({0.4, 0.3, 3.0}, 1.5 * 1.5);
    QCOMPARE(none.triangle, TriangleTree<double>::kNone);
    QCOMPARE(none.distanceSquared, 1.5 * 1.5);
    // A ray through the middle of the top and bottom faces, off the diagonals, crosses exactly two triangles, at 1 and 2 along it.
    std::vector<std::pair<std::uint32_t, double>> hits;
    tree.rayCast({0.7, 0.2, 2.0}, {0, 0, -1}, 0, [&](std::uint32_t t, double along) { hits.emplace_back(t, along); return true; });
    QCOMPARE(hits.size(), std::size_t{2});
    std::sort(hits.begin(), hits.end(), [](const auto& l, const auto& r) { return l.second < r.second; });
    QCOMPARE(hits[0].second, 1.0);
    QCOMPARE(hits[1].second, 2.0);
    // The same ray from inside crosses only the face ahead (t > 0), and one pointing away from the cube crosses nothing.
    int ahead = 0, away = 0;
    tree.rayCast({0.7, 0.2, 0.5}, {0, 0, 1}, 0, [&](std::uint32_t, double) { ++ahead; return true; });
    tree.rayCast({0.7, 0.2, 2.0}, {0, 0, 1}, 0, [&](std::uint32_t, double) { ++away; return true; });
    QCOMPARE(ahead, 1);
    QCOMPARE(away, 0);
    // Boxes are closed: a box that only touches the cube's face overlaps its triangles; one a hair away does not.
    int touching = 0, apart = 0;
    tree.queryBox({{1, -5, -5}, {2, 5, 5}}, [&](std::uint32_t) { ++touching; return true; });
    tree.queryBox({{1.0000001, -5, -5}, {2, 5, 5}}, [&](std::uint32_t) { ++apart; return true; });
    QVERIFY(touching >= 2);  // the +x face's two triangles, and every triangle that has a corner on x = 1
    QCOMPARE(apart, 0);
  }

  void everyQueryAgreesWithBruteForceOnMixedMeshes() {
    for (const std::uint64_t seed : {1ull, 2ull, 3ull}) {
      const Mesh m = soup(3000, seed);
      const TriangleTree<double> tree(m.positions.data(), m.indices.data(), m.count());
      Random rng;
      rng.s ^= 977 * seed;
      // Boxes: the set of triangles found is the set whose boxes overlap, for boxes of every size.
      for (int q = 0; q < 300; ++q) {
        AlignedBox query;
        const double reach = q % 11 == 0 ? 80 : (q % 3 == 0 ? 15 : 3);
        for (std::size_t a = 0; a < 3; ++a) {
          query.lo[a] = std::floor(100 * rng.next());
          query.hi[a] = query.lo[a] + std::floor(reach * rng.next());
        }
        std::set<std::uint32_t> found, expected;
        tree.queryBox(query, [&](std::uint32_t t) { found.insert(t); return true; });
        for (std::uint32_t t = 0; t < m.count(); ++t)
          if (boxOfTriangle(m, t).overlaps(query)) expected.insert(t);
        QCOMPARE(found, expected);
      }
      // Nearest: the distance is the least over all triangles; the point is on the triangle reported and that far away; with a bound, none when nothing is nearer.
      for (int q = 0; q < 300; ++q) {
        const V p{120 * rng.next() - 10, 120 * rng.next() - 10, 120 * rng.next() - 10};
        double best = std::numeric_limits<double>::infinity();
        for (std::uint32_t t = 0; t < m.count(); ++t) {
          const auto c = cornersOf(m, t);
          const V d = trianglegeometry::sub(p, trianglegeometry::closestPoint(p, c[0], c[1], c[2]));
          best = std::min(best, trianglegeometry::dot(d, d));
        }
        const auto found = tree.nearest(p);
        QCOMPARE(found.distanceSquared, best);
        QVERIFY(found.triangle != TriangleTree<double>::kNone);
        const V off = trianglegeometry::sub(p, found.point);
        QVERIFY(std::fabs(trianglegeometry::dot(off, off) - best) <= 1e-9 * (1 + best));
        QVERIFY(tree.nearest(p, best * 0.999 - 1e-12).triangle == TriangleTree<double>::kNone || best == 0);
        QCOMPARE(tree.nearest(p, best * 1.001 + 1e-9).distanceSquared, best);
      }
      // Rays: every triangle the line crosses ahead of the start, at the same distance along it.
      for (int q = 0; q < 200; ++q) {
        const V o{100 * rng.next(), 100 * rng.next(), 100 * rng.next()};
        V d{rng.next() - 0.5, rng.next() - 0.5, rng.next() - 0.5};
        const double len = std::sqrt(trianglegeometry::dot(d, d));
        d = {d[0] / len, d[1] / len, d[2] / len};
        std::map<std::uint32_t, double> found, expected;
        tree.rayCast(o, d, 1e-7, [&](std::uint32_t t, double along) { found[t] = along; return true; });
        for (std::uint32_t t = 0; t < m.count(); ++t) {
          const auto c = cornersOf(m, t);
          double along = 0;
          if (trianglegeometry::rayTriangle(o, d, c[0], c[1], c[2], along) && along > 1e-7 && std::isfinite(along)) expected[t] = along;
        }
        QCOMPARE(found.size(), expected.size());
        for (const auto& [t, along] : expected) {
          QVERIFY(found.count(t) == 1);
          QCOMPARE(found[t], along);
        }
      }
      // A visitor that says stop is not called again.
      int calls = 0;
      tree.queryBox({{-1000, -1000, -1000}, {1000, 1000, 1000}}, [&](std::uint32_t) { ++calls; return false; });
      QCOMPARE(calls, 1);
    }
  }

  void theSinglePrecisionFormGivesTheAnswersOfTheDoubleFormOverTheSameNumbers() {
    const Mesh m = soup(1500, 7);
    std::vector<float> narrow(m.positions.begin(), m.positions.end());
    std::vector<double> widened(narrow.begin(), narrow.end());  // what the float tree reads, as doubles
    const TriangleTree<float> a(narrow.data(), m.indices.data(), m.count());
    const TriangleTree<double> b(widened.data(), m.indices.data(), m.count());
    Random rng;
    for (int q = 0; q < 200; ++q) {
      const V p{100 * rng.next(), 100 * rng.next(), 100 * rng.next()};
      QCOMPARE(a.nearest(p).distanceSquared, b.nearest(p).distanceSquared);
      AlignedBox box{{p[0], p[1], p[2]}, {p[0] + 8, p[1] + 8, p[2] + 8}};
      std::set<std::uint32_t> fa, fb;
      a.queryBox(box, [&](std::uint32_t t) { fa.insert(t); return true; });
      b.queryBox(box, [&](std::uint32_t t) { fb.insert(t); return true; });
      QCOMPARE(fa, fb);
    }
  }

  void manyThreadsMayQueryItAtOnce() {
    const Mesh m = soup(4000, 11);
    const TriangleTree<double> tree(m.positions.data(), m.indices.data(), m.count());
    const int threads = 8, queries = 400;
    std::vector<double> serial(queries);
    std::vector<std::size_t> serialBoxes(queries);
    const auto point = [](int q) { return V{(q * 37) % 100 + 0.5, (q * 53) % 100 + 0.25, (q * 71) % 100 + 0.75}; };
    const auto run = [&](int q, double& distance, std::size_t& boxes) {
      const V p = point(q);
      distance = tree.nearest(p).distanceSquared;
      boxes = 0;
      tree.queryBox({{p[0], p[1], p[2]}, {p[0] + 6, p[1] + 6, p[2] + 6}}, [&](std::uint32_t) { ++boxes; return true; });
    };
    for (int q = 0; q < queries; ++q) run(q, serial[q], serialBoxes[q]);
    std::atomic<int> wrong{0};
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
      pool.emplace_back([&, t] {
        for (int q = t; q < queries; q += 1) {
          double d;
          std::size_t b;
          run(q, d, b);
          if (d != serial[q] || b != serialBoxes[q]) ++wrong;
        }
      });
    for (std::thread& th : pool) th.join();
    QCOMPARE(wrong.load(), 0);
  }

  void aCheckpointThatThrowsStopsTheBuildAndTheCallerKeepsNothing() {
    const Mesh m = soup(20000, 5);
    int calls = 0;
    bool stopped = false;
    try {
      const TriangleTree<double> tree(m.positions.data(), m.indices.data(), m.count(), [&] {
        if (++calls == 3) throw std::runtime_error("cancelled");
      });
      Q_UNUSED(tree);
    } catch (const std::runtime_error&) {
      stopped = true;
    }
    QVERIFY(stopped);
    QCOMPARE(calls, 3);
    // Left alone, a build of this size asks several times, so a cancel is heard while it runs and not only before and after.
    int asked = 0;
    const TriangleTree<double> whole(m.positions.data(), m.indices.data(), m.count(), [&] { ++asked; });
    QVERIFY2(asked >= 8, qPrintable(QString::number(asked)));
    QCOMPARE(whole.triangleCount(), m.count());
  }

  void itHoldsNoCopyOfTheMesh() {
    const Mesh m = soup(20000, 9);
    const TriangleTree<double> tree(m.positions.data(), m.indices.data(), m.count());
    const std::size_t meshBytes = m.positions.size() * sizeof(double) + m.indices.size() * sizeof(std::uint32_t);
    const std::size_t perTriangle = tree.bytes() / m.count();
    qInfo("the tree: %zu bytes (%zu per triangle); the mesh it reads: %zu bytes", tree.bytes(), perTriangle, meshBytes);
    // Nodes (a box and three numbers) and an order, 4 bytes a triangle: under 48 bytes a triangle. The corners of one triangle alone are 72 bytes as doubles; the two trees this
    // replaced held 72 (the signed distance's copy of every triangle) or 48 (the boxes made for the box tree) a triangle besides their nodes.
    QVERIFY2(perTriangle <= 48, qPrintable(QString::number(perTriangle)));
    QVERIFY(tree.bytes() < meshBytes);
    // An empty tree answers nothing and does not fail.
    const TriangleTree<double> empty(nullptr, nullptr, 0);
    QVERIFY(empty.empty());
    QCOMPARE(empty.nearest({0, 0, 0}).triangle, TriangleTree<double>::kNone);
    int calls = 0;
    empty.queryBox({{-1, -1, -1}, {1, 1, 1}}, [&](std::uint32_t) { ++calls; return true; });
    empty.rayCast({0, 0, 0}, {0, 0, 1}, 0, [&](std::uint32_t, double) { ++calls; return true; });
    QCOMPARE(calls, 0);
  }
};

QTEST_APPLESS_MAIN(TstTriangleTree)
#include "tst_triangle_tree.moc"
