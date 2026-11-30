// RUN: talos-opt %s --split-input-file --verify-diagnostics -o /dev/null

// Only a projected declaration permits integer backing. Declared four-state
// reflection cannot describe integer storage on its own.
module {
  // expected-error @+1 {{does not normalize to executable type 'i1'}}
  simulation.storage.decl 0 in 0 : i1 design <{
    vpi_type = #simulation.vpi_type<kind = logic, isSigned = false,
      isFourState = true, range = [0, 0], children = [], childNames = []>
  }>
}

// -----

module {
  simulation.storage.decl 0 in 0 : i1 design <{
    vpi_type = #simulation.vpi_type<kind = logic, isSigned = false,
      isFourState = true, range = [0, 0], children = [], childNames = [],
      projected = true>
  }>
  // Width checking still applies to projected storage.
  // expected-error @+1 {{does not normalize to executable type 'i8'}}
  simulation.storage.decl 1 in 0 : i8 design <{
    vpi_type = #simulation.vpi_type<kind = logic, isSigned = false,
      isFourState = true, range = [0, 0], children = [], childNames = [],
      projected = true>
  }>
}

// -----

module {
  // expected-error @+2 {{only a four-state VPI semantic type can be projected}}
  simulation.storage.decl 0 in 0 : i1 design <{
    vpi_type = #simulation.vpi_type<kind = bit, isSigned = false,
      isFourState = false, range = [0, 0], children = [], childNames = [],
      projected = true>
  }>
}

// -----

module attributes {
  test.mailbox = #simulation.vpi_type<kind = mailbox, isSigned = false,
    isFourState = false, range = [],
    children = [#simulation.vpi_type<kind = int, isSigned = true,
      isFourState = false, range = [31, 0], children = [], childNames = []>],
    childNames = []>,
  test.open = #simulation.vpi_type<kind = unpacked_open_array,
    isSigned = false, isFourState = false, range = [],
    children = [#simulation.vpi_type<kind = int, isSigned = true,
      isFourState = false, range = [31, 0], children = [], childNames = []>],
    childNames = []>,
  test.process = #simulation.vpi_type<kind = process, isSigned = false,
    isFourState = false, range = [], children = [], childNames = []>,
  test.semaphore = #simulation.vpi_type<kind = semaphore,
    isSigned = false, isFourState = false, range = [], children = [],
    childNames = []>,
  test.test = #simulation.vpi_type<kind = int, isSigned = true,
    isFourState = false, range = [31, 0], children = [], childNames = []>
} {}

// -----

// A packed array has the signedness of its packed element type.
// expected-error @+2 {{VPI fixed-array flags contradict its element or packing}}
module attributes {
  test.test = #simulation.vpi_type<kind = packed_array,
    isSigned = true, isFourState = false, range = [3, 0],
    children = [#simulation.vpi_type<kind = bit, isSigned = false,
      isFourState = false, range = [0, 0], children = [], childNames = []>],
    childNames = []>
} {}

// -----

module {
  // expected-error @+1 {{does not normalize to executable type '!simulation.class_handle<@class_a>'}}
  simulation.storage.decl 0 in 0 : !simulation.class_handle<@class_a> design <{
    vpi_type = #simulation.vpi_type<kind = class, isSigned = false,
      isFourState = false, symbol = @class_b, range = [], children = [],
      childNames = []>
  }>
}

// -----

// A zero-width packed aggregate was previously accepted and could divide by
// zero when nested below a packed array during declaration verification.
// expected-error @+2 {{packed VPI aggregate must have a nonzero bit width}}
module attributes {
  test.test = #simulation.vpi_type<kind = packed_struct,
    isSigned = false, isFourState = false, name = "empty_t", range = [],
    children = [#simulation.vpi_type<kind = bit, isSigned = false,
      isFourState = false, range = [0, 0], children = [], childNames = []>],
    childNames = ["member"], isTagged = false, isSoft = false,
    bitWidth = 0 : i64, selectableWidth = 0 : i64,
    bitstreamWidth = 0 : i64, tagBits = 0 : i64,
    childOrdinals = [0], childPackedOffsets = [0]>
} {}

// -----

// IEEE 1800-2023 7.3.2 specifies a tag's size and position only for packed
// tagged unions; an unpacked tagged union's tag is storage, not semantic type
// metadata.
// expected-error @+2 {{unpacked VPI aggregate has packed-only metadata}}
module attributes {
  test.test = #simulation.vpi_type<kind = unpacked_union,
    isSigned = false, isFourState = false, name = "tu_t", range = [],
    children = [#simulation.vpi_type<kind = int, isSigned = true,
      isFourState = false, range = [31, 0], children = [], childNames = []>],
    childNames = ["i"], isTagged = true, isSoft = false,
    bitWidth = 0 : i64, selectableWidth = 32 : i64,
    bitstreamWidth = 32 : i64, tagBits = 1 : i64,
    childOrdinals = [0], childPackedOffsets = [0]>
} {}

// -----

// An untagged soft packed union verifies; its members may differ in width.
module attributes {
  test.test = #simulation.vpi_type<kind = packed_union, isSigned = false,
    isFourState = false, name = "soft_t", range = [],
    children = [#simulation.vpi_type<kind = bit, isSigned = false,
      isFourState = false, range = [3, 0], children = [], childNames = []>,
      #simulation.vpi_type<kind = bit, isSigned = false, isFourState = false,
      range = [7, 0], children = [], childNames = []>],
    childNames = ["a", "b"], isTagged = false, isSoft = true,
    bitWidth = 8 : i64, selectableWidth = 8 : i64, bitstreamWidth = 8 : i64,
    tagBits = 0 : i64, childOrdinals = [0, 1], childPackedOffsets = [0, 0]>
} {}

// -----

// IEEE 1800-2023 7.3.1 and A.2.2.1 (union [ soft | tagged ]): soft qualifies
// only an untagged packed union.
// expected-error @+2 {{soft metadata requires an untagged packed union}}
module attributes {
  test.test = #simulation.vpi_type<kind = packed_union, isSigned = false,
    isFourState = false, name = "st_t", range = [],
    children = [#simulation.vpi_type<kind = bit, isSigned = false,
      isFourState = false, range = [3, 0], children = [], childNames = []>],
    childNames = ["a"], isTagged = true, isSoft = true, bitWidth = 5 : i64,
    selectableWidth = 5 : i64, bitstreamWidth = 5 : i64, tagBits = 1 : i64,
    childOrdinals = [0], childPackedOffsets = [0]>
} {}

// -----

// expected-error @+2 {{two-state VPI semantic type has a four-state flag}}
module attributes {
  test.test = #simulation.vpi_type<kind = bit, isSigned = false,
    isFourState = true, range = [0, 0], children = [], childNames = []>
} {}

// -----

// expected-error @+2 {{four-state VPI semantic type lacks its flag}}
module attributes {
  test.test = #simulation.vpi_type<kind = logic, isSigned = false,
    isFourState = false, range = [0, 0], children = [], childNames = []>
} {}

// -----

// expected-error @+2 {{VPI queue semantic type requires bound metadata}}
module attributes {
  test.test = #simulation.vpi_type<kind = queue, isSigned = false,
    isFourState = false, range = [],
    children = [#simulation.vpi_type<kind = bit, isSigned = false,
      isFourState = false, range = [0, 0], children = [], childNames = []>],
    childNames = []>
} {}

// -----

// expected-error @+2 {{VPI associative-array semantic type requires wildcard metadata}}
module attributes {
  test.test = #simulation.vpi_type<kind = assoc_array,
    isSigned = false, isFourState = false, range = [],
    children = [#simulation.vpi_type<kind = int, isSigned = true,
      isFourState = false, range = [31, 0], children = [], childNames = []>,
      #simulation.vpi_type<kind = string, isSigned = false,
        isFourState = false, range = [], children = [], childNames = []>],
    childNames = []>
} {}

// -----

// expected-error @+2 {{VPI aggregate semantic type requires complete layout metadata}}
module attributes {
  test.test = #simulation.vpi_type<kind = packed_struct,
    isSigned = false, isFourState = false, range = [],
    children = [#simulation.vpi_type<kind = bit, isSigned = false,
      isFourState = false, range = [0, 0], children = [], childNames = []>],
    childNames = ["member"]>
} {}

// -----

module {
  // expected-error @+1 {{does not normalize to executable type 'i8'}}
  simulation.storage.decl 0 in 0 : i8 design <{vpi_type = #simulation.vpi_type<
    kind = bit, isSigned = false, isFourState = false, range = [0, 0],
    children = [], childNames = []>}>
}

// -----

module {
  // expected-error @+1 {{does not normalize to executable type '!simulation.queue<i1, 3>'}}
  simulation.storage.decl 0 in 0 : !simulation.queue<i1, 3> design <{
    vpi_type = #simulation.vpi_type<kind = queue, isSigned = false,
      isFourState = false, range = [],
      children = [#simulation.vpi_type<kind = bit, isSigned = false,
        isFourState = false, range = [0, 0], children = [], childNames = []>],
      childNames = [], queueBound = 4 : i64>}>
}

// -----

// expected-error @+2 {{VPI semantic type kind int requires a source range}}
module attributes {
  test.test = #simulation.vpi_type<kind = int, isSigned = true,
    isFourState = false, range = [], children = [], childNames = []>
} {}

// -----

// expected-error @+2 {{VPI semantic type has an invalid named-type identity}}
module attributes {
  test.test = #simulation.vpi_type<kind = string, isSigned = false,
    isFourState = false, name = "not-a-named-type", range = [], children = [],
    childNames = []>
} {}

// -----

// expected-error @+2 {{VPI semantic type kind class requires a named-type identity}}
module attributes {
  test.test = #simulation.vpi_type<kind = class, isSigned = false,
    isFourState = false, range = [], children = [], childNames = []>
} {}

// -----

// expected-error @+2 {{VPI semantic type range must be empty or contain one left/right pair}}
module attributes {
  test.test = #simulation.vpi_type<kind = int, isSigned = true,
    isFourState = false, range = [31], children = [], childNames = []>
} {}

// -----

// expected-error @+2 {{VPI semantic type kind int requires 0 child type(s)}}
module attributes {
  test.test = #simulation.vpi_type<kind = int, isSigned = true,
    isFourState = false, range = [31, 0],
    children = [#simulation.vpi_type<kind = bit, isSigned = false,
      isFourState = false, range = [0, 0], children = [], childNames = []>],
    childNames = []>
} {}

// -----

// expected-error @+2 {{VPI enum semantic type requires a name}}
module attributes {
  test.test = #simulation.vpi_type<kind = enum, isSigned = false,
    isFourState = true, range = [],
    children = [#simulation.vpi_type<kind = logic, isSigned = false,
      isFourState = true, range = [1, 0], children = [], childNames = []>],
    childNames = []>
} {}

// -----

// expected-error @+2 {{VPI semantic type kind assoc_array requires 2 child type(s)}}
module attributes {
  test.test = #simulation.vpi_type<kind = assoc_array, isSigned = false,
    isFourState = false, range = [],
    children = [#simulation.vpi_type<kind = int, isSigned = true,
      isFourState = false, range = [31, 0], children = [], childNames = []>],
    childNames = []>
} {}

// -----

// expected-error @+2 {{VPI aggregate semantic type requires one name per field}}
module attributes {
  test.test = #simulation.vpi_type<kind = packed_struct, isSigned = false,
    isFourState = true, range = [],
    children = [#simulation.vpi_type<kind = logic, isSigned = false,
      isFourState = true, range = [0, 0], children = [], childNames = []>],
    childNames = []>
} {}

// -----

// expected-error @+2 {{VPI aggregate field randomization types must be vpiNotRand, vpiRand, or vpiRandC}}
module attributes {
  test.test = #simulation.vpi_type<kind = packed_struct,
    isSigned = false, isFourState = false, range = [],
    children = [#simulation.vpi_type<kind = bit, isSigned = false,
      isFourState = false, range = [0, 0], children = [], childNames = []>],
    childNames = ["member"], isTagged = false, isSoft = false,
    bitWidth = 1 : i64, selectableWidth = 1 : i64,
    bitstreamWidth = 1 : i64, tagBits = 0 : i64, childOrdinals = [0],
    childPackedOffsets = [0], childRandTypes = [4]>
} {}

// -----

// expected-error @+2 {{only VPI aggregate semantic types may name child fields}}
module attributes {
  test.test = #simulation.vpi_type<kind = queue, isSigned = false,
    isFourState = false, range = [],
    children = [#simulation.vpi_type<kind = bit, isSigned = false,
      isFourState = false, range = [0, 0], children = [], childNames = []>],
    childNames = ["element"]>
} {}

// -----

// expected-error @+2 {{VPI semantic type children must all be semantic type attributes}}
module attributes {
  test.test = #simulation.vpi_type<kind = queue, isSigned = false,
    isFourState = false, range = [], children = [42 : i32], childNames = []>
} {}

// -----

// expected-error @+2 {{VPI semantic type child names must all be strings}}
module attributes {
  test.test = #simulation.vpi_type<kind = packed_struct, isSigned = false,
    isFourState = false, range = [],
    children = [#simulation.vpi_type<kind = bit, isSigned = false,
      isFourState = false, range = [0, 0], children = [], childNames = []>],
    childNames = [42 : i32]>
} {}
