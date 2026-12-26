// RUN: %talos -O3 --vpi=off %s -o %t.off
// RUN: %t.off | FileCheck %s --match-full-lines
// RUN: %talos -O0 --vpi=full %s -o %t.full
// RUN: %t.full | FileCheck %s --match-full-lines

// The runtime runs processes that wake others for which generated code waits,
// and it takes the rest of such a time step over. Assignments to variables of
// more than 64 bits that it has staged before are not lost, and the order of
// execution decides for each bit (IEEE 1800-2023 4.6(b), 10.4.2).

// CHECK: 2: 3800000000000000000 1 1 zzzz0000000000000000f 1
// CHECK: 4: 3800000000000000000 2 2 zzzz0000000000000000f 2
// CHECK: 6: 3800000000000000000 3 3 zzzz0000000000000000f 3
module top;
  bit clk, a;
  bit [74:0] part;
  bit [71:0] whole;
  bit [199:0] indexed;
  logic [83:0] order;
  int n, hits;
  always #50 clk = ~clk;
  always @(a) hits++;
  initial begin
    $monitor("clk=%b", clk);
    repeat (3) begin
      #1;
      n++;
      part[73:71] <= 7;
      whole <= whole + 1;
      indexed[n * 60 +: 8] <= 8'(n);
      order <= '0;
      a = ~a;
      order[83:68] <= 'z;
      order[3:0] <= '1;
      #1 $display("%0t: %h %0d %0d %h %0d", $time, part, whole,
                  indexed[n * 60 +: 8], order, hits);
    end
    $finish(0);
  end
endmodule
