// CLAUSE: sequence iff
// SINCE: 0.3.0
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %t.exe
// Pins 9.4.2.3: the edge at t=1 (en=0) is ignored and the process wakes only at t=3. On a
// clocking block event the iff gates the event alone, so it still wakes after the Observed
// region (14.10), once the nonblocking update of that edge has happened. The condition is
// read when that event occurs, so en2, set by the nonblocking update of the t=1 edge, holds,
// and a process woken by the same event that clears rdy afterwards does not hide it. A condition
// on a clocking input reads the sample of that edge (14.13).
// CHECK-DAG: SAMPLE t=3
// CHECK-DAG: WOKE t=3
// CHECK-DAG: CB t=3 q=2
// CHECK-DAG: CB2 t=1
// CHECK-DAG: RDY t=1

module top;
  bit clk, en, en2, rdy = 1; int q;
  clocking cb @(posedge clk); input en; endclocking
  initial begin @(cb iff cb.en); $display("SAMPLE t=%0t", $time); end
  always @(posedge clk) q <= q + 1;
  always @(posedge clk) en2 <= 1;
  initial forever begin @(cb); rdy = 0; end
  initial begin @(cb iff rdy); $display("RDY t=%0t", $time); end
  initial begin @(cb iff en2); $display("CB2 t=%0t", $time); end
  initial begin @(posedge clk iff en); $display("WOKE t=%0t", $time); end
  initial begin @(cb iff en); $display("CB t=%0t q=%0d", $time, q); end
  initial begin #1 clk = 1; #1 clk = 0; en = 1; #1 clk = 1; #1; end
endmodule
