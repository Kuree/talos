// RUN: talos -O3 --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 not %t 2>&1 | FileCheck %s
// RUN: talos -O3 --vpi=off -DEARLY %s -o %t.early
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.early 2>&1 | FileCheck %s --check-prefix=DEFER
// RUN: talos -O3 --vpi=off -DLATE %s -o %t.late
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.late 2>&1 | FileCheck %s --check-prefix=DEFER
// RUN: talos -O3 --vpi=off -DCOUNT %s -o %t.count
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.count 2>&1 | FileCheck %s --check-prefix=COUNT

// At 45 the assertion sees 3 before the NBA. A simple action runs at
// once. A deferred report needs the rest of the time slot, even while
// the initial waits for its deadline (IEEE 1800-2023 4.5, 16.3, 16.4.1).
module top;
  bit clk, run;
  int q, delay = 60;
  string message = "bad";
`ifdef COUNT
  int hits;
  initial begin
    wait (run);
    wait (hits);
    $display("awake %0t", $time);
  end
`endif
  always #5 clk = !clk;
  always @(posedge clk) begin
    q <= run ? q + 1 : 0;
`ifdef EARLY
    assert #0 (q != 3) else $display("fail %0t %0d", $time, q);
`elsif LATE
    assert final (q != 3) else $display("fail %0t %0d", $time, q);
`elsif COUNT
    assert (q != 3) else hits++;
`else
    if (run)
      assert (q != 3) $display("pass %m %0t %0d", $stime, q);
      else $error("%s %m %0t %0d", message, $time, q);
`endif
  end
  initial #12 run = 1;
  initial begin
    void'($value$plusargs("delay=%d", delay));
    wait (run);
    #delay $display("done %0t %0d", $time, q);
    $finish;
  end
endmodule

// CHECK-DAG: ERROR: {{.*}}simulation time 45: bad top 45 3
// CHECK-DAG: pass top 15 0
// CHECK-DAG: pass top 65 5
// CHECK-DAG: done 72 6
// CHECK-DAG: periodic_preparations={{[1-9][0-9]*}} {{.*}}periodic_slot_drains=0
// DEFER-DAG: fail 45 3
// DEFER-DAG: done 72 6
// DEFER-DAG: periodic_slot_drains={{[1-9][0-9]*}}
// COUNT-DAG: awake 45
// COUNT-DAG: done 72 6
// COUNT-DAG: periodic_slot_drains={{[1-9][0-9]*}}
