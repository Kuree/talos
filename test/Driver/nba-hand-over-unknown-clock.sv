// RUN: %talos -O0 --vpi=off %s -o %t.o0
// RUN: %t.o0 | FileCheck %s --match-full-lines
// RUN: %talos -O3 --vpi=off --debug-check-wakeups %s -o %t.o3
// RUN: %t.o3 | FileCheck %s --match-full-lines
// RUN: %talos -O3 --vpi=read %s -o %t.read
// RUN: %t.read | FileCheck %s --match-full-lines
// RUN: %talos -O0 --vpi=off --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s --match-full-lines

// A process that waits for `beat` with a real variable needs the runtime, so the
// generated schedule and the runtime share one calendar. The X on `clk` stops
// the generated clock loop, and the runtime runs the rest of the time step. A
// process that this step wakes assigns the variable again. Its update is the
// last one (IEEE 1800-2023 4.6(b), 10.4.2).

// CHECK: clk=x beats=2 rises=1 woken=0 count=1
module top;
  logic clk = 0;
  bit beat, kick, woken;
  int count, rises;
  real beats;
  initial forever begin
    @(posedge beat);
    beats += 1;
  end
  always #4 clk = ~clk;
  always #3 beat = ~beat;
  always @(posedge beat) clk <= 1'bx;
  always @(posedge clk) rises++;
  always @(kick) begin
    woken <= 0;
    count++;
  end
  initial begin
    #5;
    woken <= 1;
    kick = 1;
    #9 $display("clk=%b beats=%0d rises=%0d woken=%b count=%0d", clk, beats,
                rises, woken, count);
    $finish(0);
  end
endmodule
