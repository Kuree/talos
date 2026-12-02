//===- VPIValueChangeQueue.h - Coherent change publications ------*- C++
//-*-===//
#ifndef TALOS_RUNTIME_VPI_VALUE_CHANGE_QUEUE_H
#define TALOS_RUNTIME_VPI_VALUE_CHANGE_QUEUE_H

#include "VPIValueChangePool.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <utility>
#include <vector>

namespace talos::runtime {

// One coherent packed-root publication, after both four-state planes have
// committed. Payloads are snapshots: a later write must not change the value
// delivered for an earlier publication. Selectors are filtered by the adapter.
//
// The planes cover `width` bits of the root starting at bit `base` (the
// adapter publishes only the span of the root that registrations watch). A
// span of at most 64 bits carries its four planes inline and never allocates.
// A wider span carries them in `words`, 4 * wideWordCount(width) uint64_t laid
// out as [old value][old unknown][new value][new unknown], each plane in
// ascending bit order from bit `base`. The producer's words are copied by
// publish(); the pointer a drain visitor sees is valid only for that call.
struct VPIPackedChangePublication {
  uint64_t alias = 0;
  uint64_t oldValue = 0, oldUnknown = 0;
  uint64_t newValue = 0, newUnknown = 0;
  uint64_t time = 0;
  uint32_t width = 0;
  // Where the planes start within the watched root: bit `base` of the root is
  // bit 0 of the planes. The adapter snapshots only the watched span of a root.
  uint32_t base = 0;
  const uint64_t *words = nullptr;

  static size_t wideWordCount(uint32_t width) { return (width + 63) / 64; }
  const uint64_t *oldValueWords() const { return words; }
  const uint64_t *oldUnknownWords() const {
    return words + wideWordCount(width);
  }
  const uint64_t *newValueWords() const {
    return words + 2 * wideWordCount(width);
  }
  const uint64_t *newUnknownWords() const {
    return words + 3 * wideWordCount(width);
  }

  // Does any bit of the window [offset, offset + selectedWidth) differ between
  // the old and new value or unknown plane?
  bool changes(uint32_t offset, uint32_t selectedWidth) const {
    if (!width || !selectedWidth || offset >= width ||
        selectedWidth > width - offset)
      return false;
    if (width > 64) {
      if (!words)
        return false;
      const uint64_t end = uint64_t{offset} + selectedWidth;
      for (uint64_t word = offset / 64; word <= (end - 1) / 64; ++word) {
        uint64_t diff = (oldValueWords()[word] ^ newValueWords()[word]) |
                        (oldUnknownWords()[word] ^ newUnknownWords()[word]);
        const uint64_t low = word * 64;
        if (offset > low)
          diff &= ~uint64_t{0} << (offset - low);
        if (end < low + 64)
          diff &= (uint64_t{1} << (end - low)) - 1;
        if (diff)
          return true;
      }
      return false;
    }
    uint64_t mask =
        selectedWidth == 64 ? UINT64_MAX : (uint64_t{1} << selectedWidth) - 1;
    return ((((oldValue ^ newValue) | (oldUnknown ^ newUnknown)) >> offset) &
            mask) != 0;
  }
};

// C6: a VPI-issued change waits until its issuing application routine returns
// to the simulator. Enter ClientScope around the *application routine*, never
// around vpi_put_value. The simulator explicitly drains after that routine
// returns, before executing further design work. Native/VM store adapters may
// drain immediately after a coherent publication, outside an application call.
// This class owns no VPI handles and does not certify any native writer.
template <typename Record> class VPIValueChangeQueue {
  struct Pending {
    VPIPackedChangePublication publication;
    uint64_t revision;
    size_t arena; // First word of a wide publication's planes in `wideArena`.
  };
  VPIValueChangePool<Record> registrations;
  std::vector<Pending> pending;
  // Planes of the queued wide publications, in publication order. A drained
  // publication is copied out before its visitor runs, so growth during a
  // visitor never invalidates what the visitor sees. Emptied with the queue.
  std::vector<uint64_t> wideArena;
  std::vector<uint64_t> drainScratch; // The event a visitor is running.
  size_t head = 0;
  size_t queued = 0;
  uint32_t clients = 0;
  bool draining = false;

public:
  class ClientScope {
    VPIValueChangeQueue &queue;

  public:
    explicit ClientScope(VPIValueChangeQueue &queue) : queue(queue) {
      assert(queue.clients != UINT32_MAX);
      ++queue.clients;
    }
    ~ClientScope() { --queue.clients; }
    ClientScope(const ClientScope &) = delete;
    ClientScope &operator=(const ClientScope &) = delete;
  };

  uint64_t add(uint64_t alias, Record record) {
    return registrations.add(alias, std::move(record));
  }
  bool remove(uint64_t id) noexcept { return registrations.remove(id); }
  Record *find(uint64_t id) { return registrations.find(id); }
  bool watches(uint64_t alias) const { return registrations.watches(alias); }
  uint32_t size() const { return registrations.size(); }
  void appendIDs(std::vector<uint64_t> &ids) const {
    registrations.appendIDs(ids);
  }
  size_t pendingCount() const { return queued; }
  // Words held for queued wide publications; zero when the queue is empty.
  size_t wideArenaWords() const { return wideArena.size(); }

  // Invalid geometry and unchanged values publish nothing. No VPI callback is
  // invoked here, including when a publication came from inside vpi_put_value.
  bool publish(VPIPackedChangePublication publication) {
    if (!publication.width || (publication.width > 64 && !publication.words))
      return false;
    if (!registrations.watches(publication.alias))
      return true;
    // changes() masks to the width, so the producer's planes are compared
    // before anything is copied.
    if (!publication.changes(0, publication.width))
      return true;
    if (publication.width <= 64) {
      const uint64_t mask = publication.width == 64
                                ? UINT64_MAX
                                : (uint64_t{1} << publication.width) - 1;
      publication.oldValue &= mask;
      publication.oldUnknown &= mask;
      publication.newValue &= mask;
      publication.newUnknown &= mask;
    }
    if (queued == pending.size()) {
      if (pending.size() > pending.max_size() / 2)
        return false;
      // Grow only at the live high-water mark. A callback that publishes one
      // replacement event on every invocation reuses the same ring slots.
      std::rotate(pending.begin(), pending.begin() + head, pending.end());
      head = 0;
      pending.resize(pending.empty() ? 8 : pending.size() * 2);
    }
    // The ring has room: nothing below can fail but the arena insert, which
    // leaves the arena as it was when it throws.
    size_t arena = 0;
    if (publication.width > 64) {
      // Copy the planes (snapshot) and clear bits above the width.
      const size_t count =
          VPIPackedChangePublication::wideWordCount(publication.width);
      arena = wideArena.size();
      wideArena.insert(wideArena.end(), publication.words,
                       publication.words + 4 * count);
      const unsigned tail = publication.width % 64;
      if (tail)
        for (unsigned plane = 0; plane != 4; ++plane)
          wideArena[arena + plane * count + count - 1] &=
              (uint64_t{1} << tail) - 1;
      publication.words = nullptr;
    }
    pending[(head + queued) & (pending.size() - 1)] = {
        publication, registrations.revision(), arena};
    ++queued;
    return true;
  }

  // A callback may remove registrations, add registrations, publish more
  // changes or recursively request a drain. Each publication uses its captured
  // registration frontier; callback-induced changes run after the callback
  // returns. The local event copy survives pending-vector growth.
  template <typename Visitor> void drain(Visitor &&visitor) {
    if (clients || draining)
      return;
    struct Guard {
      VPIValueChangeQueue &queue;
      explicit Guard(VPIValueChangeQueue &queue) : queue(queue) {
        queue.draining = true;
      }
      ~Guard() {
        queue.draining = false;
        if (!queue.queued) {
          queue.head = 0;
          queue.wideArena.clear();
        }
      }
    } guard(*this);
    while (queued) {
      Pending event = pending[head];
      head = (head + 1) & (pending.size() - 1);
      --queued;
      if (event.publication.width > 64) {
        // drain cannot re-enter, so one scratch buffer serves every event.
        const size_t count = 4 * VPIPackedChangePublication::wideWordCount(
                                     event.publication.width);
        drainScratch.assign(wideArena.begin() + event.arena,
                            wideArena.begin() + event.arena + count);
        event.publication.words = drainScratch.data();
      }
      if (!queued)
        wideArena.clear();
      registrations.visit(event.publication.alias, event.revision,
                          [&](uint64_t id, Record &record) {
                            ClientScope client(*this);
                            visitor(id, record, event.publication);
                          });
    }
  }
};
} // namespace talos::runtime

#endif
