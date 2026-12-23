// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.4.2.1, 14.10, 25.9: a process that another event of the
// list, or the clocking event itself, wakes and that waits again in the same
// time step sees the clocking block event of that step, also where a virtual
// interface selects the clocking block.
interface bus;
  bit clock;
  clocking cb @(posedge clock);
  endclocking
endinterface

module top;
  bit other, enable = 1;
  int edges;
  bus b(), unused();
  virtual bus v = b;
  string seen[4];
  always @(posedge b.clock) edges <= edges + 1;
  function automatic void log(int row);
    seen[row] = {seen[row], $sformatf(" %0t:%0d", $time, edges)};
  endfunction

  always @(v.cb or posedge other) log(0);
  always @(v.cb or posedge b.clock) log(1);
  initial forever begin @(posedge b.clock); @(v.cb or posedge other); log(2); end
  initial forever begin @(posedge other); #0 @(v.cb or negedge b.clock); log(3); end

  initial begin
    // The clock, then the other event in the same time step.
    #10 b.clock = 1;
    #0 other = 1;
    #5 b.clock = 0;
    other = 0;
    // The other event first.
    #5 other = 1;
    #0 b.clock = 1;
    #5 b.clock = 0;
    other = 0;
    // Both at once.
    #5 b.clock = 1;
    other = 1;
    #5 b.clock = 0;
    other = 0;
    // The clock alone.
    #5 b.clock = 1;
    #1;
    foreach (seen[i]) $display("%0d%s", i, seen[i]);
    $finish(0);
  end
endmodule

// CHECK: 0 10:0 10:1 20:1 20:2 30:2 30:3 40:4
// CHECK-NEXT: 1 10:0 10:1 20:1 20:2 30:2 30:3 40:3 40:4
// CHECK-NEXT: 2 10:0 20:2 30:3 40:4
// CHECK-NEXT: 3 10:1 20:2 30:3
