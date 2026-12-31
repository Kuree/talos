// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A sampled constraint operand is evaluated as a whole before solving
// (IEEE 1800-2023 16.9.3, 18.5.11, 18.12).
module top;
  bit x, c;
  bit [1:0] y;
  int runs;
  function automatic bit prior();
    return $past(x, 1, , @(posedge c));
  endfunction
  always_comb begin
    automatic bit [1:0] r;
    void'(std::randomize(r) with {r == {prior(), $sampled(x)};});
    y = r;
    runs++;
  end
  initial begin
    #1 x = 1;
    #0 $display("%b %0d", y, runs);
    #1 c = 1;
    #0 $display("%b %0d", y, runs);
    #1 #0 $display("%b %0d", y, runs);
  end
endmodule

// CHECK: 00 1
// CHECK-NEXT: 01 2
// CHECK-NEXT: 11 3
