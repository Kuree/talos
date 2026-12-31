// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=SIM
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s
// RUN: %t.2s | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

`timescale 1ns/1ns

// IEEE 1800-2023 30.4.3, 30.5.3: processes that cannot write any procedural
// specify-path destination do not retain activation marks, even when they call
// user functions.
module path_cell(input wire c, d, output logic y = 0);
  always @(posedge c) y = d;
  specify
    (posedge c => (y : d)) = 2;
  endspecify
endmodule

module top;
  bit c, clk;
  wire y;
  path_cell u(c, 1'b1, y);

  function automatic int add_step(input int a, b);
    return a + b;
  endfunction

  int n1, n2;
  always @(posedge clk) n1 <= add_step(n1, 1);
  always @(posedge clk) n2 <= add_step(n2, 2);

  initial #1 c = 1;
  always #5 clk = !clk;

  initial begin
    #49 $display("out %0d %0d %0d", y, n1, n2);
    $finish(0);
  end
endmodule

// SIM-COUNT-1: simulation.timing_path.mark_activation
// SIM-NOT: simulation.timing_path.mark_activation
// CHECK: out 1 5 10
