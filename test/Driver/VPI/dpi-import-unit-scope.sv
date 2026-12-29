// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -c %t/relay.c -I%resource_dir/include -o %t/relay.o
// RUN: talos --vpi=full %t/design.sv %t/relay.o -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 35.5.3. The import belongs to the compilation unit.
// The C code selects the module's scope before calling its export.
// CHECK: answer 98

//--- design.sv
import "DPI-C" context function int relay();
module top;
  int value;
  export "DPI-C" function peek;
  function automatic int peek();
    return value;
  endfunction
  initial begin
    value = 96;
    $display("answer %0d", $unit::relay() + 2);
  end
endmodule

//--- relay.c
#include "svdpi.h"
extern int peek(void);
int relay(void) {
  svScope previous = svSetScope(svGetScopeFromName("top"));
  int result = peek();
  svSetScope(previous);
  return result;
}
