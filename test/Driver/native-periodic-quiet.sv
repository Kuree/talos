// RUN: talos -O3 --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 TALOS_RT_CHECK_QUIET=1 %t 2>&1 | FileCheck %s
// RUN: talos -O3 --vpi=off --debug-check-wakeups %s -o %t.debug
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 TALOS_RT_CHECK_QUIET=1 %t.debug 2>&1 | FileCheck %s --check-prefix=SHARED
// RUN: talos -O3 --vpi=off -DDEFER %s -o %t.defer
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 TALOS_RT_CHECK_QUIET=1 %t.defer 2>&1 | FileCheck %s --check-prefix=DEFER
// RUN: talos -O3 --vpi=off -DFINISH %s -o %t.finish
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 TALOS_RT_CHECK_QUIET=1 %t.finish 2>&1 | FileCheck %s --check-prefix=STOP

// The event control arms at the deadline between edges, sees the
// NBA at 35 and resumes once (IEEE 1800-2023 4.5, 9.4.2).
module top;
  bit c;
  int q, delay = 20;
  always #5 c = !c;
  always @(posedge c) begin
    q <= q + 1;
`ifdef DEFER
    assert final (q != 2) else $display("report %0d %0d", $time, q);
`elsif FINISH
    if (q == 2) $finish;
`else
    assert (q < 8) else $fatal(1, "overflow");
`endif
  end
  initial begin
    void'($value$plusargs("delay=%d", delay));
    #12;
    #delay;
    @(q);
    $display("awake %0d %0d", $time, q);
    $finish;
  end
endmodule

// CHECK-DAG: awake 35 4
// CHECK-DAG: periodic_quiet_edges={{[1-9][0-9]*}}
// SHARED-DAG: awake 35 4
// SHARED-DAG: periodic_quiet_edges=0
// DEFER-DAG: report 25 2
// DEFER-DAG: awake 35 4
// DEFER-DAG: periodic_quiet_edges=0
// STOP-DAG: simulation time 25
// STOP-DAG: periodic_quiet_edges={{[1-9][0-9]*}}
