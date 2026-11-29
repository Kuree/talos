// RUN: talos --vpi=full --saif=%t.saif %s -o %t.exe
// RUN: not --status=19 %t.exe > %t.out 2>&1
// RUN: FileCheck %s < %t.out

// IEEE 1800-2023 20.10, 38.36.3: $fatal ends the simulation with an error, and
// the exit status stays that error when SAIF output succeeds and the
// end-of-simulation VPI callbacks run.
module fatal_exit_status_saif_vpi;
  int x = 0;
  initial #5 $fatal(1, "boom x=%0d", x);
  final $display("final x=%0d", x);
endmodule

// CHECK: FATAL: {{.*}}fatal-exit-status-saif-vpi.sv:[[# @LINE - 4]]: fatal_exit_status_saif_vpi: simulation time 5: boom x=0
// CHECK-NEXT: final x=0
// CHECK-NOT: error:
