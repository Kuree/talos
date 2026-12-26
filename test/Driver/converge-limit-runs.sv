// RUN: %talos -O3 --vpi=off %s -o %t.exe
// RUN: %t.exe --converge-limit=2500000 +n=2000000 | FileCheck %s --check-prefix=NBA --implicit-check-not=error
// RUN: not %t.exe --converge-limit=2500000 +n=6000000 2>&1 | FileCheck %s --check-prefix=LONG
// RUN: not %t.exe --converge-limit=500000 +rounds 2>&1 | FileCheck %s --check-prefix=ROUNDS

// Which rounds of the generated coordinator are runs of a process (IEEE
// 1800-2023 4.5). One that only commits a nonblocking assignment is none
// (4.4.2.4), so a block that runs two million times stays below the limit. The
// error names no process that the design does not have.

// NBA: done 2000000 at 3
// LONG: error: the design did not converge at time 1: a process ran 2500000 times without time advancing
// LONG-NEXT: still running: always at {{.*}}converge-limit-runs.sv:[[@LINE+20]]:3 (top)
// LONG-NEXT: This is a limit
// ROUNDS: error: the design did not converge at time 0: a process ran 500000 times without time advancing
// ROUNDS-NOT: initial
// ROUNDS: still running: always at
// ROUNDS-NOT: initial
// ROUNDS: This is a limit
module top;
  bit clk, a, b, c, started;
  int n, k, m;
  initial if (!$value$plusargs("n=%d", n)) n = 1;
  always #1 clk = !clk;
  always @(posedge clk) begin
    if (started) begin
      $display("done %0d at %0t", k, $time);
      $finish(0);
    end
    started <= 1;
    a <= 1;
  end
  always @(a) begin
    k++;
    if (k < n) a <= !a;
  end

  initial if ($test$plusargs("rounds"))
    repeat (3) begin
      #0 m = 800000;
      b = !b;
    end
  always @(b) c = !c;
  always @(c) begin
    m--;
    if (m > 0) b = !b;
  end
endmodule
