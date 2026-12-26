// RUN: %talos -O3 --vpi=off %s -o %t.exe
// RUN: not %t.exe --converge-limit=100 +loop=delay 2>&1 | FileCheck %s --check-prefix=DELAY
// RUN: not %t.exe --converge-limit=100 +loop=fork 2>&1 | FileCheck %s --check-prefix=FORK
// RUN: not %t.exe --converge-limit=100 +loop=wait 2>&1 | FileCheck %s --check-prefix=WAIT
// RUN: %t.exe --converge-limit=100 | FileCheck %s --check-prefix=ENDS --implicit-check-not=error

// IEEE 1800-2023 4.5: loops that the runtime's own queues run also hold the
// time slot. A fork statement counts as one, since each of its processes runs
// only once or twice (9.3.2), and so does each evaluation of the condition of
// a wait (9.4.3).

// DELAY: error: the design did not converge at time 1: a process ran 100 times without time advancing
// DELAY-NEXT: still running: initial at {{.*}}converge-limit-runtime.sv:27:3 (top)
// DELAY-NEXT: This is a limit
// FORK: error: the design did not converge at time 1: a process ran 100 times without time advancing
// FORK: still running: {{.*}} at {{.*}}converge-limit-runtime.sv:{{[0-9]+}}:{{[0-9]+}} (top
// WAIT: error: the design did not converge at time 1: a process ran 100 times without time advancing
// WAIT-DAG: still running: initial at {{.*}}converge-limit-runtime.sv:27:3 (top)
// WAIT-DAG: still running: initial at {{.*}}converge-limit-runtime.sv:34:3 (top)
// ENDS: end
module top;
  string loop;
  int n;
  bit started;
  function automatic bit reached(int value); return value < 0; endfunction

  initial begin
    void'($value$plusargs("loop=%s", loop));
    started = 1;
    #1;
    if (loop == "delay" || loop == "wait") forever #0 n++;
    if (loop == "fork") forever begin fork #0 n++; join end
  end
  initial begin
    wait (started);
    if (loop == "wait") wait (reached(n));
    #5 $display("end");
    $finish(0);
  end
endmodule
