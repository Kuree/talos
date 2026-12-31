// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.9.3, 16.14.6: sampled value functions in functions and
// initial blocks without an inferred clock resolve to default clocking, and
// advance on every clock tick whether called or not.
module top;
  bit c1, c2;
  int x;
  default clocking cb @(posedge c1); endclocking
  always #5 c1 = !c1;
  always #8 c2 = !c2;

  function automatic int f_past();
    return $past(x);
  endfunction

  always @(posedge c2) begin
    if (x == 6)
      $display("fn %0d inferred %0d", f_past(), $past(x));
  end

  initial begin
    #2; x = 1;
    #10; x = 2;
    #10; x = 3;
    #10; x = 4;
    #10; x = 5;
    #10; x = 6;
    #10; $finish(0);
  end

  initial begin
    #16; $display("init1 %0d %0d", $past(x), f_past());
    #20; $display("init2 %0d %0d", $past(x), f_past());
  end
endmodule

// CHECK: init1 2 2
// CHECK-NEXT: init2 4 4
// CHECK-NEXT: fn 6 inferred 4
