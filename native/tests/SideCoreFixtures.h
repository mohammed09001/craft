#pragma once

// TEST CODE ONLY: a product that still needs a side core. A block with a blind hole opening on +x, one on -x and one on +z: three directions, which two halves that leave in two directions
// (step 053) cannot free, and which opposing halves along x with a side core along z can. (The block with holes on two faces used to be this example; it now gets two halves.)

#include "IMeshGeometryEngine.h"

namespace craft::fixtures {

inline MeshPayload blockWithHolesInThreeDirections(IMeshGeometryEngine& engine) {
  SolidPtr part = engine.box({{-15, -15, -15}, {15, 15, 15}});
  part = engine.subtract(part, engine.cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));   // opens on +x
  part = engine.subtract(part, engine.cylinder(4, 14, 32, {-1, 0, 0}, {-4, 5.07, 4.91}));  // opens on -x
  part = engine.subtract(part, engine.cylinder(4, 14, 32, {0, 0, 1}, {-5.21, -5.07, 4}));  // opens on +z
  return engine.meshFromSolid(part, {}, "block with blind holes on +x, -x and +z");
}

/// Four directions: holes opening on +x, -x, +z and +y. Opposing halves along x leave the +z hole and the +y hole to two side cores that leave along different directions (z and y); no single direction frees both.
inline MeshPayload blockWithHolesInFourDirections(IMeshGeometryEngine& engine) {
  SolidPtr part = engine.box({{-15, -15, -15}, {15, 15, 15}});
  part = engine.subtract(part, engine.cylinder(4, 14, 32, {1, 0, 0}, {4, -5.13, -4.87}));   // opens on +x
  part = engine.subtract(part, engine.cylinder(4, 14, 32, {-1, 0, 0}, {-4, 5.07, 4.91}));  // opens on -x
  part = engine.subtract(part, engine.cylinder(4, 14, 32, {0, 0, 1}, {-5.21, -5.07, 4}));  // opens on +z
  part = engine.subtract(part, engine.cylinder(4, 14, 32, {0, 1, 0}, {6.03, 4, 7.11}));    // opens on +y
  return engine.meshFromSolid(part, {}, "block with blind holes on +x, -x, +z and +y");
}

}  // namespace craft::fixtures
