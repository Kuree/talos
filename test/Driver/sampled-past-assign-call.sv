// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A continuous assignment and a combinational procedure can read the history
// of a function call. Before the first tick it is the call with the default
// sampled values (IEEE 1800-2023 10.3.2, 16.5.1, 16.9.3).
module top;
  bit c;
  int a = 3;
  int z;
  function automatic int twice(int x);
    return 2 * x;
  endfunction
  wire [31:0] y;
  assign y = $past(twice(a), 1, , @(posedge c));
  always_comb z = $past(twice(a), 1, , @(posedge c));
  initial begin
    #1 a = 4;
    #1 $display("%0d %0d", y, z);
    #1 c = 1;
    #1 c = 0;
    a = 5;
    #1 $display("%0d %0d", y, z);
    #1 c = 1;
    #1 #0 $display("%0d %0d", y, z);
  end
endmodule

// CHECK: 6 6
// CHECK-NEXT: 8 8
// CHECK-NEXT: 10 10
