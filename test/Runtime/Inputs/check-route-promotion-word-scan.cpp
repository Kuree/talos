#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" {
extern uint8_t __talos_state_value[], __talos_state_unknown[];
extern uint8_t __talos_eval_selected_variant_v1_0;
extern uint64_t __talos_eval_route_promotion_hints_v1[];
void __talos_eval_route_promotion_scan_v1();
void __talos_eval_promotion_invalidate_range_v1(uint64_t, uint64_t);
void __talos_eval_promotion_recheck_range_v1(uint64_t, uint64_t);
}

// The route covers bit 8 (reset), bits 16-31 (q, r) and bits 32-551 (table).
// Both planes are 69 bytes of state followed by an 8-byte guard word.
static void setUnknown(unsigned bit, bool unknown) {
  uint8_t mask = uint8_t(1u << (bit % 8));
  if (unknown)
    __talos_state_unknown[bit / 8] |= mask;
  else
    __talos_state_unknown[bit / 8] &= uint8_t(~mask);
}

int main() {
  std::memset(__talos_state_value, 0, 77);
  std::memset(__talos_state_unknown, 0, 77);
  // The seeded pending bit certifies a fully known route.
  __talos_eval_route_promotion_scan_v1();
  assert(__talos_eval_selected_variant_v1_0);

  // An X/Z in the partial last word revokes the selector. The failed check
  // remembers that exact masked word as its negative hint.
  setUnknown(551, true);
  __talos_eval_promotion_invalidate_range_v1(551, 1);
  assert(!__talos_eval_selected_variant_v1_0);
  __talos_eval_route_promotion_scan_v1();
  assert(!__talos_eval_selected_variant_v1_0);
  assert(__talos_eval_route_promotion_hints_v1[0] == 8);
  assert(__talos_eval_route_promotion_hints_v1[1] == 0xffffffffffull);

  // A second X/Z in an earlier word while that one remains: the hint answers
  // before any full scan, which would have recorded the earlier word.
  setUnknown(100, true);
  __talos_eval_promotion_invalidate_range_v1(100, 1);
  __talos_eval_route_promotion_scan_v1();
  assert(!__talos_eval_selected_variant_v1_0);
  assert(__talos_eval_route_promotion_hints_v1[0] == 8);
  setUnknown(100, false);

  // Clearing it promotes again: a stale hint only starts the full scan.
  setUnknown(551, false);
  __talos_eval_promotion_recheck_range_v1(551, 1);
  __talos_eval_route_promotion_scan_v1();
  assert(__talos_eval_selected_variant_v1_0);

  // X/Z between certified ranges, or after the table in its last word, is not
  // evidence against the route (IEEE 1800-2023 6.3.1).
  setUnknown(9, true);
  setUnknown(552, true);
  __talos_eval_promotion_invalidate_range_v1(8, 8);
  assert(!__talos_eval_selected_variant_v1_0);
  __talos_eval_route_promotion_scan_v1();
  assert(__talos_eval_selected_variant_v1_0);
  setUnknown(9, false);
  setUnknown(552, false);

  // An X/Z inside a full-word run sets an unmasked hint. When it moves, the
  // stale hint falls through to a full scan, which finds and records the new
  // one.
  setUnknown(300, true);
  __talos_eval_promotion_invalidate_range_v1(300, 1);
  __talos_eval_route_promotion_scan_v1();
  assert(!__talos_eval_selected_variant_v1_0);
  assert(__talos_eval_route_promotion_hints_v1[0] == 4);
  assert(__talos_eval_route_promotion_hints_v1[1] == ~0ull);
  setUnknown(300, false);
  setUnknown(100, true);
  __talos_eval_promotion_invalidate_range_v1(100, 1);
  __talos_eval_route_promotion_scan_v1();
  assert(!__talos_eval_selected_variant_v1_0);
  assert(__talos_eval_route_promotion_hints_v1[0] == 1);
  setUnknown(100, false);
  __talos_eval_promotion_recheck_range_v1(100, 1);
  __talos_eval_route_promotion_scan_v1();
  assert(__talos_eval_selected_variant_v1_0);
  std::puts("route promotion word scans passed");
}
