// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Sampling a constant net select watches only its longest static prefix,
// including through a function (IEEE 1800-2023 9.2.2.2.1, 9.2.2.3, 16.5.1).
interface bus;
  bit [3:0] d;
  wire [3:0] n = d;
endinterface

module top;
  bus b();
  int runs, base;
  bit en = 1, y;
  function automatic bit selected();
    return $sampled(b.n[1]);
  endfunction
  always_latch if (en) begin
    y = selected();
    runs++;
  end
  initial begin
    #2 #0 base = runs;
    #1 b.d[3] = 1;
    #1;
    #1 b.d[1] = 1;
    #0 $display("%0d %b", runs - base, y);
    #1 #0 $display("%0d %b", runs - base, y);
  end
endmodule

// CHECK: 0 0
// CHECK-NEXT: 1 1
