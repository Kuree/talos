// RUN: talos -O3 --vpi=off %s -o %t
// RUN: env TALOS_RT_CHECK_QUIET=1 TALOS_RT_VERIFY_UNKNOWN_SUMMARY=1 TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s
// RUN: env TALOS_RT_CHECK_QUIET=1 TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t +delay=28 2>&1 | FileCheck %s --check-prefix=TIE
// RUN: talos -O3 --vpi=off --two-state %s -o %t.two
// RUN: env TALOS_RT_CHECK_QUIET=1 %t.two 2>&1 | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --vpi=off --native-scheduler=generic %s -o %t.generic
// RUN: %t.generic 2>&1 | FileCheck %s --check-prefix=VALUES

// The X driven after the delay reaches the stages at 35 and 45.
// With delay 28 the next assignment coincides with the silent fall
// at 40 (IEEE 1800-2023 4.5, 4.9.4, 9.4.1).
module top;
  bit c;
  int q, delay = 27;
  logic a = 0, b = 0, in = 0;
  initial forever #5 c = !c;
  always @(posedge c) begin
    q <= q + 1;
    a <= in;
    b <= a;
  end
  initial begin
    void'($value$plusargs("delay=%d", delay));
    @(posedge c);
    #delay;
    in = 1'bx;
    #7 $display("first %b %b", a, b);
    in = 1;
    #13 $display("second %b %b", a, b);
    $display("end %0d %0d", $time, q);
    $finish;
  end
endmodule

// CHECK-DAG: periodic_quiet_edges={{[1-9][0-9]*}}
// CHECK-DAG: end 52 5
// CHECK-DAG: first x 0
// CHECK-DAG: second 1 x
// VALUES: first x 0
// VALUES-NEXT: second 1 x
// TIE-DAG: periodic_quiet_edges={{[1-9][0-9]*}}
// TIE-DAG: end 53 5
// TIE-DAG: first x 0
// TIE-DAG: second 1 x
// TWO: first 0 0
// TWO-NEXT: second 1 0
