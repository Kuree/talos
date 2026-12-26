// RUN: %talos -O3 --vpi=off %s -o %t.off
// RUN: %t.off | FileCheck %s --match-full-lines
// RUN: %talos -O3 --vpi=read %s -o %t.read
// RUN: %t.read | FileCheck %s --match-full-lines
// RUN: %talos -O0 --vpi=full %s -o %t.full
// RUN: %t.full | FileCheck %s --match-full-lines
// RUN: %talos -O0 --vpi=off --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s --match-full-lines

// An assignment of the value that a variable already holds still takes place if
// an earlier one is pending, and it is the last one that counts (IEEE 1800-2023
// 4.6(b), 10.4.2). Here the runtime takes the rest of a time step over between
// the two, so that the earlier one waits in its queue.

// CHECK: 3: 0 0 1 00f0 1 1
// CHECK: 6: 0 0 0 00f0 2 2
// CHECK: 9: 0 0 1 00f0 3 3
module top;
  bit clk, a, b, same, self, woken;
  logic [15:0] part = 16'h00f0;
  int hits, others;
  always #50 clk = ~clk;
  always @(a) begin
    hits++;
    woken <= 1;
  end
  always @(b) others++;
  initial begin
    $monitor("clk=%b", clk);
    repeat (3) begin
      // The runtime takes over a time step without a nonblocking assignment.
      #1 b = ~b;
      #0;
      #1 same <= 1;
      self <= 1;
      part <= '1;
      a = ~a;
      #0 same <= 0;
      self <= self;
      woken <= hits[0];
      part[15:8] <= '0;
      part[3:0] <= '0;
      #1 $display("%0t: %b %b %b %h %0d %0d", $time, same, self, woken, part,
                  hits, others);
    end
    $finish(0);
  end
endmodule
