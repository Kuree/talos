// RUN: not talos -emit-sim %s -o %t 2>&1 | FileCheck %s
// CHECK-NOT: error:
// CHECK: error: function 'external_fn' is a DPI import in a net delay
// CHECK-NOT: error:
module top;
  import "DPI-C" function int external_fn(int x);
  function automatic int delay_of(int x);
    return external_fn(x);
  endfunction
  bit d;
  wire #(delay_of(1)) y;
  assign y = d;
endmodule
