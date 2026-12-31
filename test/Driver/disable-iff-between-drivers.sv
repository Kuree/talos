// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 4.9.1, 16.12. At time 8 either bit can change first.
// The unequal pair cancels the attempt from time 6 before time 18.
// CHECK: failures=0
module top;
  bit c, s;
  int f, j = 1;
  bit [7:0] x;
  for (genvar b = 0; b < 8; b++) assign x[b] = s;
  always #6 c = !c;
  assert property (@(posedge c) disable iff (x[j+:1] != x[5]) 1 |=> 0) else f++;
  initial begin
    #8 s = 1;
    #12 $display("failures=%0d", f);
    $finish(0);
  end
endmodule
