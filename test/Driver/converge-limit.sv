// RUN: %talos -O3 --vpi=off %s -o %t.exe
// RUN: not %t.exe --converge-limit=100 +loop=comb 2>&1 | FileCheck %s --check-prefix=COMB
// RUN: not %t.exe --converge-limit=100 +loop=nba 2>&1 | FileCheck %s --check-prefix=NBA
// RUN: %t.exe --converge-limit=100 | FileCheck %s --check-prefix=ENDS --implicit-check-not=error
// RUN: not %t.exe --converge-limit=x 2>&1 | FileCheck %s --check-prefix=OPTION

// IEEE 1800-2023 4.5: time advances only once every region of the time slot is
// empty. Processes that keep waking each other hold it forever, here inside of
// the generated coordinator. A process that runs more than --converge-limit
// times in one slot ends the simulation with an error that names it.

// COMB: error: the design did not converge at time 35: a process ran 100 times without time advancing
// COMB-NEXT: still running: always_comb at {{.*}}converge-limit.sv:30:3 (top)
// COMB: --converge-limit=N raises it, 0 turns it off.
// NBA: error: the design did not converge at time 35: a process ran 100 times without time advancing
// NBA-NEXT: still running: always at {{.*}}converge-limit.sv:32:3 (top)
// NBA: --converge-limit=N raises it, 0 turns it off.
// ENDS: q=9
// OPTION: invalid argument
module top;
  bit clk, a, b, comb, nba;
  int q, k;
  string loop;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    q <= q + 1;
    if (q == 3) begin comb <= loop == "comb"; k <= loop == "nba"; end
    if (q == 9) begin $display("q=%0d", q); $finish(0); end
  end
  always_comb a = comb & ~b;
  always_comb b = a;
  always @(k)
    if (k != 0) k <= k + 1;
  initial void'($value$plusargs("loop=%s", loop));
endmodule
