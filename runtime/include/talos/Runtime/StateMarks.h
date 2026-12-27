//===- StateMarks.h - Layout of native state write marks --------*- C++ -*-===//

#ifndef TALOS_RUNTIME_STATEMARKS_H
#define TALOS_RUNTIME_STATEMARKS_H

#include <cstdint>

namespace talos::runtime {

// A byte for a whole import, then one per block of the physical plane
// (including its guard word), then one per block of those bytes, and so on
// until at most one block remains. A nonzero child always has a marked parent.
// Both planes share the same tree. Size and depth depend only on the layout.
struct StateMarks {
  static constexpr unsigned shift = 7;
  static constexpr uint64_t block = 1 << shift;

  struct Level {
    uint64_t offset;
    uint64_t count;
    unsigned logBytes;
    bool root() const { return count <= block; }
    Level next() const {
      return {offset + count, (count + block - 1) / block, logBytes + shift};
    }
  };

  static Level leaves(uint64_t planeBytes) {
    return {1, (planeBytes + block - 1) / block, shift};
  }
  static uint64_t size(uint64_t planeBytes) {
    Level level = leaves(planeBytes);
    while (!level.root())
      level = level.next();
    return level.offset + level.count;
  }
};

} // namespace talos::runtime

#endif
