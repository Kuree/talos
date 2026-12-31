// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A function shared by a procedural caller and a combinational caller has
// the same strictly prior history for both (IEEE 1800-2023 16.9.3).
module top;
  bit c;
  int x = 7, y;
  default clocking cb @(posedge c); endclocking
  function automatic int prior();
    return $past(x);
  endfunction
  always_comb y = prior();
  initial begin
    #1 x = 11;
    #2 c = 1;
    #2 #0 $display("%0d %0d", y, prior());
  end
endmodule

// CHECK: 11 11
