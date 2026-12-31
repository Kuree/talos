// RUN: not talos %s -o %t 2>&1 | FileCheck %s

// A comparison of a virtual interface handle in a concurrent assertion is not
// supported yet, and nothing says so. The message then gives the place of the
// statement.
interface ifc;
endinterface
module top;
  virtual ifc object;
  bit clk;

  assert property (@(posedge clk) object == null);
endmodule

// CHECK: silent-failure-location.sv":[[#@LINE-3]]:{{[0-9]+}}): error: the design uses something that the compiler does not support, but pass '{{.*}}' did not report what it is
