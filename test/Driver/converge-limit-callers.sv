// RUN: %talos -O3 --vpi=off %s -o %t.exe
// RUN: %t.exe --converge-limit=1300000 | FileCheck %s --check-prefix=CALLERS --implicit-check-not=error
// RUN: not %t.exe --converge-limit=100 +loop=relay +warm=999000 2>&1 | FileCheck %s --check-prefix=RELAY
// RUN: not %t.exe --converge-limit=850000 +loop=retest 2>&1 | FileCheck %s --check-prefix=RETEST
// RUN: not %t.exe --converge-limit=850000 +loop=writes 2>&1 | FileCheck %s --check-prefix=WRITES

// What shares a count of runs in one time slot (IEEE 1800-2023 4.5). Processes
// that only call the same task do not: each of the four callers of `burst` stays
// below the limit. The processes that one fork statement makes do, also where
// each of them makes the next one (9.3.2). A process that evaluates the
// condition of its wait and goes on waiting has run (9.4.3), also where the
// condition writes.

// CALLERS-COUNT-4: done at 0
// CALLERS: end
// RELAY: error: the design did not converge at time 1: a process ran 100 times without time advancing
// RELAY-NEXT: still running: fork at {{.*}}converge-limit-callers.sv:[[@LINE+22]]:9 (top.lane[2].relay)
// RELAY-NEXT: This is a limit
// RETEST: error: the design did not converge at time 1: a process ran 850000 times without time advancing
// RETEST-NEXT: still running: initial at {{.*}}converge-limit-callers.sv:[[@LINE+51]]:3 (top)
// RETEST-NOT: end
// WRITES: error: the design did not converge at time 1: a process ran 850000 times without time advancing
// WRITES-NEXT: still running: initial at {{.*}}converge-limit-callers.sv:[[@LINE+49]]:3 (top)
// WRITES-NOT: end
module top;
  string loop;
  int warm;
  int value, other, tests;
  event second, third;
  initial if (!$value$plusargs("loop=%s", loop)) loop = "none";

  task automatic burst;
    repeat (1200000) #0;
    $display("done at %0t", $time);
  endtask
  for (genvar i = 0; i < 3; i++) begin : lane
    task automatic relay;
      fork
        begin
          #0;
          relay();
        end
      join_none
    endtask
    initial begin
      #1;
      if (loop == "relay" && i == 2) begin
        if ($value$plusargs("warm=%d", warm)) repeat (warm) #0;
        relay();
      end
    end
  end
  initial begin #0; if (loop == "none") burst(); end
  initial begin #0; if (loop == "none") burst(); end
  initial begin
    #0;
    if (loop == "none") fork burst(); join_none
    if (loop == "none") fork burst(); join_none
  end

  // Three processes in turn wake one that waits.
  function automatic bit never(int value); return value < 0; endfunction
  function automatic bit neverCounts(int value);
    tests++;
    return value < 0;
  endfunction
  task automatic toggle;
    if (loop == "retest") repeat (700000) #0 value ^= 1;
    if (loop == "writes") repeat (700000) #0 other ^= 1;
  endtask
  initial wait (never(value)) $display("unexpected");
  initial wait (neverCounts(other)) $display("unexpected");
  initial begin #1; toggle(); ->second; end
  initial begin @second; toggle(); ->third; end
  initial begin @third; toggle(); end
  initial begin
    #5 $display("end");
    $finish(0);
  end
endmodule
