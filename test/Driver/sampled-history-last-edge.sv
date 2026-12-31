// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.9.3. Even in Postponed, the edge at time 3 cannot
// contribute to the history. There is no subsequent time step.
module top;
  bit clk, a, y, z;
  int edges;
  assign y = $past(a, 1, , @(posedge clk));
  always_comb z = $past(a, 1, , @(posedge clk));
  always @(posedge y) edges++;
  initial begin
    #1 a = 1;
    #2 clk = 1;
    $strobe("%0d %b %b %b %0d", $time, y, z,
            $past(a, 1, , @(posedge clk)), edges);
  end
  final $display("end %0d", $time);
endmodule

// CHECK: 3 0 0 0 0
// CHECK-NEXT: end 3
