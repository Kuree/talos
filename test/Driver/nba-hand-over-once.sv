// RUN: %talos -O0 --vpi=off %s -o %t.o0
// RUN: %t.o0 | FileCheck %s --match-full-lines
// RUN: %talos -O3 --vpi=off --debug-check-wakeups %s -o %t.o3
// RUN: %t.o3 | FileCheck %s --match-full-lines

// The runtime takes a time step over at #0. An assignment that is pending then
// takes place once, before the later ones of the same variable, and not again
// after them (IEEE 1800-2023 4.6(b), 10.4.2).

// CHECK: 00 00
module top;
  bit clk, woken;
  bit [7:0] part, whole;
  always #5 clk = ~clk;
  always @(posedge clk) begin end
  always @(woken) begin end
  initial repeat (2) begin end
  task step();
    #0;
    woken = ~woken;
    part[4:2] <= 7;
    whole <= 7;
    #0;
    part[4:2] <= 0;
    whole <= 0;
  endtask
  initial begin
    step();
  end
  initial begin
    #10 $display("%h %h", part, whole);
    $finish(0);
  end
endmodule
