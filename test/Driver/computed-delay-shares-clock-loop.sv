// RUN: talos -O3 --explain-scheduler %s -o %t.exe 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe +delay=404 > %t.out 2> %t.diag
// RUN: FileCheck %s --check-prefix=BETWEEN < %t.out && FileCheck %s --check-prefix=DIAG < %t.diag
// RUN: %t.exe +delay=405 | FileCheck %s --check-prefix=EDGE && %t.exe +delay=0 | FileCheck %s --check-prefix=ZERO
// RUN: talos -O0 %s -o %t.o0 && %t.o0 +delay=405 | FileCheck %s --check-prefix=EDGE
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc +delay=405 | FileCheck %s --check-prefix=EDGE
// RUN: talos -O3 -DLOOP --explain-scheduler %s -o %t.loop 2>&1 | FileCheck %s --check-prefix=LOOP
// RUN: %t.loop +delay=404 | FileCheck %s --check-prefix=BETWEEN

// A time-out that is read when the simulation starts, beside a process that
// changes a queue at each clock edge. The compiled clock loop shares its time
// steps with the runtime and does not end at each edge. The delay ends in a
// time step of its own, or before the nonblocking assignments of an edge
// (IEEE 1800-2023 4.5, 9.4.1, 10.4.2).

// The queue process needs the runtime at each of the 100 edges; --explain-scheduler
// names it once, while the clock loop still runs the rest.
// PLAN: computed-delay-shares-clock-loop.sv:[[#@LINE+19]]:{{[0-9]+}}: remark: the fast clock loop leaves this block to the runtime: always process in top: this operation has no generated code
// PLAN-NOT: remark:
// DIAG: talos-signal-diagnostics {{.*}}aot_fallbacks=0 {{.*}}eval_dispatches=100 {{.*}}periodic_clocks_high_water=1

// In a loop the delay can be #0, for which the clock loop does not share its
// time steps. One line names the delay and its place, followed by the queue block.
// LOOP: computed-delay-shares-clock-loop.sv:[[#@LINE+22]]:{{[0-9]+}}: remark: the fast clock loop stops while other processes wait: initial process in top: waits for #0 or for a delay that is computed
// LOOP-NEXT: computed-delay-shares-clock-loop.sv:[[#@LINE+12]]:{{[0-9]+}}: remark: the fast clock loop leaves this block to the runtime: always process in top: this operation has no generated code
// LOOP-NOT: remark:

module top;
  bit clk;
  int count, delay, sum;
  int items[$];

  always #5 clk = ~clk;
  always @(posedge clk) count <= count + 1;
  // Reads what the previous edge assigned.
  always @(posedge clk) begin
    items.push_back(count);
    if (items.size() > 4) sum += items.pop_front();
  end

  initial begin
    void'($value$plusargs("delay=%d", delay));
`ifdef LOOP
    repeat (1)
`endif
      #(delay);
    $display("delay ends at %0t with %0d", $time, count);
  end
  initial #1001 begin
    $display("end count=%0d size=%0d sum=%0d", count, items.size(), sum);
    $finish(0);
  end
endmodule

// BETWEEN: delay ends at 404 with 40
// BETWEEN-NEXT: end count=100 size=4 sum=4560
// EDGE: delay ends at 405 with 40
// EDGE-NEXT: end count=100 size=4 sum=4560
// ZERO: delay ends at 0 with 0
// ZERO-NEXT: end count=100 size=4 sum=4560
