// RUN: talos -emit-sim %s | FileCheck %s

// IEEE 1800-2023 14.16, 10.4.2: a synchronous drive evaluates its right-hand
// side when it executes. The helper that carries the drive to its clocking
// event receives a copy of a queue, so changing the source afterwards does
// not change the driven value.
module clocking_drive_copy;
  logic clk = 0;
  int q[$];
  int src[$];
  always #5 clk = ~clk;
  default clocking cb @(posedge clk);
    output q;
  endclocking
  initial begin
    src = '{1, 2};
    ##1;
    cb.q <= src;
    src.push_back(3);
    #1;
    $display("q.size=%0d", q.size());
    $finish;
  end
endmodule

// The drive follows the ##1 wait.
// CHECK: simulation.clocking_block_event.pending
// CHECK: [[COPY:%[0-9]+]] = simulation.container.clone
// CHECK-NEXT: simulation.spawn @{{.*}}$clocking_output.{{[0-9]+}}({{.*}}, [[COPY]])
