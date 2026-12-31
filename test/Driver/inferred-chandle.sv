// RUN: talos -emit-sim %s -o - | FileCheck %s

// Read the chandle when the procedure runs. It cannot be an entry in the
// inferred list (6.14), even when it is passed by value to a DPI import.
module top;
  import "DPI-C" function int query(input chandle context_ptr);
  chandle p;
  int a, b;
  always_comb a=query(p);
  always @* b=(p==null);
endmodule

// CHECK: simulation.dpi.call
// CHECK-NOT: simulation.suspend.change
// CHECK: simulation.return
// CHECK-NOT: simulation.suspend.change
