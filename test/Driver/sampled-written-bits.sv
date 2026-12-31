// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 11.5.3. The write covers the single-bit
// function read. A wider read remains sensitive to the unwritten bits.
module top;
  bit [3:0] a, b;
  int runs, partial_runs;
  function automatic bit low();
    return $sampled(a[2]);
  endfunction
  always_comb begin
    a[3:2] = {1'b1, ~low()};
    runs++;
  end
  always_comb begin
    b[3:2] = ~$sampled(b[2:1]);
    partial_runs++;
  end
  initial begin
    #2 b[1] = 1;
    #1 #0 $display("%b %0d %b %0d", a, runs, b, partial_runs);
    #1 #0 $display("%b %0d %b %0d", a, runs, b, partial_runs);
  end
endmodule

// CHECK: 1100 1 0010 2
// CHECK-NEXT: 1100 1 0010 2
