//===- OverrideWords.h - Force and assign masks -----------------*- C++ -*-===//

#ifndef TALOS_RUNTIME_LIB_OVERRIDEWORDS_H
#define TALOS_RUNTIME_LIB_OVERRIDEWORDS_H

#include "ProcessPacking.h"
#include "RuntimeInternal.h"

namespace talos::runtime {

inline bool ownsOverride(const talos_rt_context *context, uint64_t owner) {
  if (context->dynamicForceOwners.hasOwner(owner) ||
      context->dynamicAssignOwners.hasOwner(owner))
    return true;
  for (const auto &object : context->managedOverrides)
    for (const auto &field : object.second) {
      const auto &state = field.second;
      if ((state.forceActive && state.forceOwner == owner) ||
          (state.assignActive && state.assignOwner == owner))
        return true;
    }
  return false;
}

// One piece of a variable, wholly within a word of the state's masks.
// Values in a transition are relative to the piece, including both planes.
// The caller holds the context lock throughout the operation.
struct OverrideWord {
  uint64_t start, width;
  size_t limb() const { return start / 64; }
  unsigned shift() const { return start % 64; }
  uint64_t mask() const { return packedWidthMask(width) << shift(); }

  template <typename Plane> uint64_t bits(const Plane &plane) const {
    return limb() < plane.size() ? plane[limb()] & mask() : 0;
  }

  struct Change {
    uint64_t oldValue, oldUnknown, value, unknown, written;
    uint64_t changed() const {
      return (oldValue ^ value) | (oldUnknown ^ unknown);
    }
  };

  Change update(talos_rt_context *context, uint64_t written, uint64_t value,
                uint64_t unknown) const {
    uint64_t oldV = context->stateValue[limb()];
    uint64_t oldU = context->stateUnknown[limb()];
    uint64_t nextV = (oldV & ~written) | (value & written);
    uint64_t nextU = (oldU & ~written) | (unknown & written);
    if (written) {
      context->stateValue[limb()] = nextV;
      context->stateUnknown[limb()] = nextU;
    }
    return {(oldV & mask()) >> shift(), (oldU & mask()) >> shift(),
            (nextV & mask()) >> shift(), (nextU & mask()) >> shift(),
            written >> shift()};
  }

  // A reevaluation can have lost ownership of individual bits (10.6.1).
  Change drive(talos_rt_context *context, bool assign, uint64_t owner,
               uint64_t value, uint64_t unknown) const {
    uint64_t selected = mask();
    if (owner &&
        !(assign ? context->dynamicAssignOwners : context->dynamicForceOwners)
             .ownsRange(start, width, owner))
      for (uint64_t i = 0; i != width; ++i)
        if (!talos_rt_override_owner_matches_unlocked(context, start + i,
                                                      assign, owner))
          selected &= ~(uint64_t{1} << (shift() + i));
    uint64_t visible = selected;
    value <<= shift();
    unknown <<= shift();
    if (assign) {
      context->setAssignBits(limb(), selected);
      context->assignValue[limb()] =
          (context->assignValue[limb()] & ~selected) | (value & selected);
      context->assignUnknown[limb()] =
          (context->assignUnknown[limb()] & ~selected) | (unknown & selected);
      visible &= ~bits(context->forceMask);
    } else {
      context->setForceBits(limb(), selected);
    }
    Change change = update(context, visible, value, unknown);
    // Even a hidden assign claims its part of the generated state.
    change.written = selected >> shift();
    return change;
  }

  // Only the variable bits with an active driver change on release.
  // A procedural assign hides the retained continuous value (10.6.2).
  Change release(talos_rt_context *context, bool assign,
                 uint64_t reevaluated = 0) const {
    uint64_t released = bits(assign ? context->assignMask : context->forceMask);
    if (released) {
      if (assign)
        context->clearAssignBits(limb(), released);
      else
        context->clearForceBits(limb(), released);
    }
    released &= ~(bits(context->forceMask) | reevaluated);
    uint64_t assigned = released & bits(context->assignMask);
    uint64_t retained = released & ~assigned & bits(context->continuousMask);
    uint64_t value = 0, unknown = 0;
    if (assigned) {
      value = context->assignValue[limb()] & assigned;
      unknown = context->assignUnknown[limb()] & assigned;
    }
    if (retained) {
      value |= context->continuousValue[limb()] & retained;
      unknown |= context->continuousUnknown[limb()] & retained;
    }
    return update(context, assigned | retained, value, unknown);
  }

  // The generated planes can have newer bits outside this write.
  void mirror(uint8_t *plane, uint64_t written, uint64_t value) const {
    if (!plane || !written)
      return;
    if (written != packedWidthMask(width))
      value =
          (value & written) | (loadPackedBytes(plane, start, width) & ~written);
    storePackedBytes(plane, start, width, value);
  }
};

template <typename Visit>
inline void forOverrideWords(uint64_t begin, uint64_t width, Visit visit) {
  for (uint64_t offset = 0; offset < width;) {
    uint64_t start = begin + offset;
    uint64_t count = std::min<uint64_t>(64 - start % 64, width - offset);
    visit(OverrideWord{start, count}, offset);
    offset += count;
  }
}

// Net aliases can be scattered across the state. Group consecutive
// destinations in each word, keeping the net resolver's traversal order.
template <bool force> class NetForceWords {
public:
  explicit NetForceWords(talos_rt_context *context) : context(context) {}
  void add(uint64_t bit) {
    if (bit / 64 != limb) {
      flush();
      limb = bit / 64;
    }
    mask |= uint64_t{1} << (bit % 64);
  }
  void flush() {
    if (!mask)
      return;
    if constexpr (force)
      context->setForceBits(limb, mask);
    else
      context->clearForceBits(limb, mask);
    mask = 0;
  }

private:
  talos_rt_context *context;
  size_t limb = 0;
  uint64_t mask = 0;
};

} // namespace talos::runtime

#endif
