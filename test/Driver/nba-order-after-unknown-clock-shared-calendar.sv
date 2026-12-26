// RUN: %talos -O0 --vpi=off %s -o %t.o0
// RUN: %t.o0 | FileCheck %s --match-full-lines
// RUN: %talos -O3 --vpi=off --debug-check-wakeups %s -o %t.o3
// RUN: %t.o3 | FileCheck %s --match-full-lines
// RUN: %talos -O3 --vpi=read %s -o %t.read
// RUN: %t.read | FileCheck %s --match-full-lines
// RUN: %talos -O0 --vpi=off --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s --match-full-lines

// A process that waits for `beat` with a real variable needs the runtime, so the
// generated schedule and the runtime share one calendar. After an X on `clk` the
// generated clock loop gives up, and the runtime runs the rest of the
// simulation. The updates take place in the order of the assignments (IEEE
// 1800-2023 4.6(b), 10.4.2).

// CHECK: 6: 00 10 0
module top;
  logic clk = 0;
  bit beat;
  bit [7:0] part, whole;
  bit [199:0] wide;
  int rises;
  real beats;
  initial forever begin
    @(posedge beat);
    beats += 1;
  end
  always #4 clk = ~clk;
  always #3 beat = ~beat;
  always @(posedge beat) clk <= 1'bx;
  always @(posedge clk) rises++;
  initial begin
    #5 part[rises] <= 1;
    part[1] <= 0;
    whole[rises] <= 1;
    whole <= 8'h10;
    wide[rises + 60 +: 8] <= 1;
    wide[68:61] <= 0;
    #1 $display("%0t: %h %h %0d", $time, part, whole, wide != 0);
    $finish(0);
  end
endmodule
