// RUN: talos -O1 --vpi=off --two-state %s -o %t
// RUN: %t | FileCheck %s

// A process waiting on a signal runs once for each change (IEEE 1800-2023
// 9.4.2). The pass action of an assertion is a run-time task. While one is
// alive, the runtime also holds the waits of the compiled processes. They must
// not run a second time for a change that compiled code has delivered, on the
// clock of the compiled loop, on a wire, or on a variable that is written by
// two processes merged into one body.
// The attempt of the last clock edge passes at the end of simulation, before the
// final procedure (16.12.2, 9.2.3).
module dut;
  bit clk, enable, pin;
  int direct, changes, steps, passes, writes, rises;
  wire gated = clk & enable;
  always
    #5 clk = !clk;
  always @(negedge clk)
    enable <= ~enable;

  always @(posedge clk)
    direct <= direct + 1;
  always @(posedge clk) begin
    pin = ~pin;
    writes <= writes + 1;
  end
  always @(posedge pin)
    rises <= rises + 1;
  always @(posedge gated or negedge gated)
    changes <= changes + 1;
  initial
    #1 repeat(3) begin
      @(posedge gated);
      steps++;
      @(posedge pin);
    end
check:
  assert property (@(negedge clk) 1 |=> 1)
    passes++;

  initial
    #101 $finish;
  final
    $display("direct=%0d gated=%0d writes=%0d rises=%0d steps=%0d passes=%0d",
             direct, changes, writes, rises, steps, passes);
endmodule

// CHECK: direct=10 gated=10 writes=10 rises=5 steps=3 passes=10
