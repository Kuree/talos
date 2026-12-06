// RUN: talos -DLEVEL=2 %s -o %t
// RUN: %t | FileCheck %s

// Talos treats -D as an explicit override of this source definition.
`define LEVEL 3
module top;
  initial begin
    $display("level=%0d", `LEVEL);
    $finish;
  end
endmodule

// CHECK: level=2
