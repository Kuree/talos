// RUN: not talos --vpi=off -DCHARACTER -emit-sim %s -o /dev/null 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHARACTER
// RUN: not talos --vpi=off -DDECIMAL -emit-sim %s -o /dev/null 2>&1 \
// RUN:   | FileCheck %s --check-prefix=DECIMAL
// RUN: not talos --vpi=off -DSTRUCT -emit-sim %s -o /dev/null 2>&1 \
// RUN:   | FileCheck %s --check-prefix=STRUCT
// RUN: not talos --vpi=off -DREAL -emit-sim %s -o /dev/null 2>&1 \
// RUN:   | FileCheck %s --check-prefix=REAL
// RUN: not talos --vpi=off -DSTRING -emit-sim %s -o /dev/null 2>&1 \
// RUN:   | FileCheck %s --check-prefix=STRING
// RUN: not talos --vpi=off -DCHARACTER_REAL -emit-sim %s -o /dev/null 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHARACTER-REAL

// IEEE 1800-2023 21.3.4.3 (lrm-2023.txt:44174-44178): the integer specifiers
// read into integral types and shall not be used with an unpacked aggregate,
// so a static format that does is a compile error. The LRM does not cover a
// real or string destination; those keep the diagnostics Talos gave before
// the unpacked-aggregate check (a %c into a string reads the character, as
// scan-byte-array-destination.sv shows).

module scan_integer_specifier_destination_invalid;
  byte fixed[4];
  struct {logic [3:0] low; logic [3:0] high;} pair;
  real number;
  string word;
  int n;
  initial begin
`ifdef CHARACTER
    n = $sscanf("c", "%c", fixed);
`elsif DECIMAL
    n = $sscanf("7", "%d", fixed);
`elsif STRUCT
    n = $sscanf("7", "%h", pair);
`elsif REAL
    n = $sscanf("7", "%d", number);
`elsif STRING
    n = $sscanf("7", "%b", word);
`elsif CHARACTER_REAL
    n = $sscanf("c", "%c", number);
`endif
  end
endmodule

// CHARACTER: error: $sscanf %c destination is an unpacked aggregate; an integer specifier shall not read into one
// DECIMAL: error: $sscanf %d destination is an unpacked aggregate; an integer specifier shall not read into one
// STRUCT: error: $sscanf %h destination is an unpacked aggregate; an integer specifier shall not read into one
// REAL: error: $sscanf %d destination has no packed width
// STRING: error: $sscanf %b destination has no packed width
// CHARACTER-REAL: error: cannot convert string to 'f64'
