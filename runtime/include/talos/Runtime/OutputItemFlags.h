//===- OutputItemFlags.h - Shared formatted-output flags ------*- C -*-===//

#ifndef TALOS_RUNTIME_OUTPUTITEMFLAGS_H
#define TALOS_RUNTIME_OUTPUTITEMFLAGS_H

#include <stdint.h>

// Serialized simulation output-list flags shared by simulation IR lowering
// and the design-bytecode interpreter. These are distinct from the runtime
// argument flags produced after output-list conversion.
typedef uint32_t talos_rt_output_item_flags;
enum {
  TALOS_RT_OUTPUT_ITEM_SIGNED = 1u << 0,
  TALOS_RT_OUTPUT_ITEM_OMITTED = 1u << 1,
  TALOS_RT_OUTPUT_ITEM_REAL = 1u << 2,
  TALOS_RT_OUTPUT_ITEM_STRING = 1u << 3,
  TALOS_RT_OUTPUT_ITEM_CONTAINER = 1u << 4,
  TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT = 1u << 5,
  TALOS_RT_OUTPUT_ITEM_CLASS = 1u << 6,
  // %p prints the managed string as a string literal, as in a structure
  // (IEEE 1800-2023 21.2.1.6, 5.9).
  TALOS_RT_OUTPUT_ITEM_STRING_LITERAL = 1u << 7,
  TALOS_RT_OUTPUT_ITEM_VIRTUAL_INTERFACE = 1u << 8,
  TALOS_RT_OUTPUT_ITEM_PROCESS = 1u << 9,
  // An enum, or with a run-time format a packed structure or string literal, is
  // carried as two physical operands: its packed value, followed by the text
  // that %p prints. An empty text stands for the value. With
  // TALOS_RT_OUTPUT_ITEM_CONTAINER, the first operand is a container.
  TALOS_RT_OUTPUT_ITEM_ENUM = 1u << 10,
  // One logical direct-net item is carried as its packed value followed by
  // the net handle. The handle is consulted only by the %v strength format;
  // every other conversion uses the packed snapshot normally. Together with
  // TALOS_RT_OUTPUT_ITEM_ENUM, the text for %p stands between the two.
  TALOS_RT_OUTPUT_ITEM_NET = 1u << 11,
  // One recursively integral unpacked aggregate is carried as three managed
  // strings: its assignment-pattern rendering, followed by its independently
  // leaf-padded two-state and four-state raw encodings.
  TALOS_RT_OUTPUT_ITEM_RAW_AGGREGATE = 1u << 12,
  // A real value produced directly by $realtime keeps the invoking scope's
  // time precision when it is displayed without an explicit conversion.
  TALOS_RT_OUTPUT_ITEM_REAL_TIME = 1u << 13,
  // Only %p can print the operand: a managed string that is its assignment
  // pattern, or a container whose elements are no characters. With any other
  // conversion of a run-time format, the type of the operand is wrong (IEEE
  // 1800-2023 21.2.1.1, 21.3.3).
  TALOS_RT_OUTPUT_ITEM_PATTERN = 1u << 14,
  TALOS_RT_OUTPUT_ITEM_ALL = (1u << 15) - 1
};

// How many physical operands the item with these flags has.
static inline uint32_t
talos_rt_output_item_operands(talos_rt_output_item_flags flags) {
  if ((flags & TALOS_RT_OUTPUT_ITEM_OMITTED) != 0)
    return 0;
  if ((flags & TALOS_RT_OUTPUT_ITEM_RAW_AGGREGATE) != 0)
    return 3;
  return 1 + ((flags & TALOS_RT_OUTPUT_ITEM_ENUM) != 0 ? 1 : 0) +
         ((flags & TALOS_RT_OUTPUT_ITEM_NET) != 0 ? 1 : 0);
}

#endif // TALOS_RUNTIME_OUTPUTITEMFLAGS_H
