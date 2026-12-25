// XFAIL: *
// RUN: %split-file %s %t
// RUN: talos -O3 --vpi=off %t/g05.sv -o %t/g05.native && \
// RUN:   %t/g05.native | FileCheck %t/g05.sv && \
// RUN:   %t/g05.native +sleep | FileCheck %t/g05.sv

// A change that generated code has published and one that the runtime publishes
// must not wake one process twice (IEEE 1800-2023 9.4.2). Native code counts
// twice today, but in this design only at -O3: -O0 to -O2 and bytecode are right.

//--- g05.sv
// A fork between two blocking assignments: the reader sees both signals high only once.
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
    fork begin #1000; gate = 1; end join_none
    b = 1;
    #1;
    $display("double=%0d ticks=%0d gate=%0b",hits > 1,ticks,gate);
    $finish;
  end
endmodule
// CHECK: double=0 ticks=1 gate=0{{$}}
