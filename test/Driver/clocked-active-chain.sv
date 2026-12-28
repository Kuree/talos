// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The clocked body runs at the end of Active. Its blocking write wakes
// another Active process. Both run before the initial resumes after #0
// (IEEE 1800-2023 4.4.2.2-3, 4.5, 9.4.2).
module top;
  bit clk;
  int a, q, z;
  initial begin
    @(posedge clk);
    #0 $display("seen %0d", z);
  end
  always @(a) z = a + 2;
  always @(posedge clk) begin
    q <= q + 1;
    a = 6;
  end
  always #5 clk = !clk;
  initial begin
    #6 $display("end %0d %0d", q, z);
    $finish(0);
  end
endmodule

// CHECK: seen 8
// CHECK-NEXT: end 1 8
