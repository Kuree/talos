// RUN: %split-file %s %t
// RUN: talos -O3 --vpi=off %t/g04.sv -o %t/g04.native && \
// RUN:   %t/g04.native | FileCheck %t/g04.sv && \
// RUN:   %t/g04.native +sleep | FileCheck %t/g04.sv

// A change that generated code has published and one that the runtime publishes
// must not wake one process twice (IEEE 1800-2023 9.4.2). Its ready bit is the
// one record of the wake, whoever runs the rest of the time step.

//--- g04.sv
// A force between two blocking assignments: the reader runs once or twice, but sees both signals high only once.
module top;
  bit clk, a, b, gate;
  int hits, ticks, idle;
  always #5 clk = ~clk;
  always @(posedge clk) ticks <= ticks+1;
  always @(a or b) if (a && b) hits++;
  initial if ($test$plusargs("sleep")) fork begin #1000; idle++; end join_none
  initial begin
    #7;
    a = 1;
    force gate = 1;
    b = 1;
    #1;
    $display("double=%0d ticks=%0d gate=%0b",hits > 1,ticks,gate);
    $finish;
  end
endmodule
// CHECK: double=0 ticks=1 gate=1{{$}}
