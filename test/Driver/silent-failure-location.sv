// RUN: not talos %s -o %t 2>&1 | FileCheck %s

// Name the virtual interface variable that cannot be sampled in the
// assertion, at the reference that needs its value.
interface ifc;
endinterface
module top;
  virtual ifc object;
  bit clk;

  assert property (@(posedge clk) object == null);
endmodule

// CHECK: silent-failure-location.sv":[[#@LINE-3]]:35): error: cannot sample 'top.object'
// CHECK-NOT: error:
