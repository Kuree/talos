// RUN: %talos -O0 --vpi=off %s -o %t.o0
// RUN: %t.o0 | FileCheck %s --match-full-lines
// RUN: %talos -O3 --vpi=off --debug-check-wakeups %s -o %t.o3
// RUN: %t.o3 | FileCheck %s --match-full-lines
// RUN: %talos -O3 --vpi=read %s -o %t.read
// RUN: %t.read | FileCheck %s --match-full-lines
// RUN: %talos -O0 --vpi=off --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s --match-full-lines

// After an X on a clock that the design writes itself the generated clock loop
// gives up, and the runtime runs the rest of the simulation. In every later time
// step and in every round of the NBA region, the updates of a variable take
// place in the order of the assignments (IEEE 1800-2023 4.6(b), 10.4.2).

// CHECK: 23: 00 10 0 00
// CHECK-NEXT: 33: 00 10 0 00
module top;
  logic clk = 0;
  bit beat, kick;
  bit [7:0] part, whole, second;
  bit [199:0] wide;
  int idx = 1, rises;
  always #4 clk = ~clk;
  always #3 beat = ~beat;
  always @(posedge beat) clk <= 1'bx;
  always @(posedge clk) rises++;
  always @(kick) begin
    second[idx] <= 1;
    second[1] <= 0;
  end
  initial begin
    #20;
    repeat (2) begin
      #2 part[idx] <= 1;
      part[1] <= 0;
      whole[idx] <= 1;
      whole <= 8'h10;
      wide[idx + 60 +: 8] <= 1;
      wide[68:61] <= 0;
      kick <= ~kick;
      #1 $display("%0t: %h %h %0d %h", $time, part, whole, wide != 0, second);
      #7;
    end
    $finish(0);
  end
endmodule
