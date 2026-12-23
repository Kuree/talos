// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 14.10, 25.9: a process that an event of the time step of the
// clocking event wakes, such as the clocking event itself, and that then waits
// for the clocking block event sees the one of that time step, also where a
// virtual interface selects the clocking block.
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
  string seen[5];
  always @(posedge b.clock) edges <= edges + 1;
  function automatic void log(int row);
    seen[row] = {seen[row], $sformatf(" %0t:%0d", $time, edges)};
  endfunction

  initial forever begin @(posedge b.clock); @(v.cb); log(0); end
  initial forever begin @(posedge b.clock); @(v.cb iff enable); log(1); end
  initial forever begin @(posedge other); #0 @(v.cb); log(2); end
  initial forever begin @(posedge b.clock); @(b.cb); log(3); end
  always @(v.cb) log(4);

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

// CHECK: 0 10:1 20:2 30:3 40:4
// CHECK-NEXT: 1 10:1 20:2 30:3 40:4
// CHECK-NEXT: 2 10:1 20:2 30:3
// CHECK-NEXT: 3 10:1 20:2 30:3 40:4
// CHECK-NEXT: 4 10:1 20:2 30:3 40:4
