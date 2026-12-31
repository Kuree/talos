// RUN: talos -O3 --explain-scheduler %s -o %t 2> %t.err
// RUN: FileCheck %s --check-prefix=EXPLAIN --allow-empty --implicit-check-not='clock loop' --input-file=%t.err
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.diag
// RUN: FileCheck %s --input-file=%t.out
// RUN: FileCheck %s --check-prefix=DIAG --input-file=%t.diag

// IEEE 1800-2023 4.4.2.9, 21.2.3, 21.3.2: a $monitor or $fmonitor displays at
// the end of a time step that changes the value of an argument. The generated
// clock loop compares the bits that the arguments use, so it serves the whole
// design, however little of the design is anything else and wherever the
// monitor starts, and only a change takes a time step out of it.
module top;
  bit clk;
  int count;
  always #1 clk = ~clk;
  always @(posedge clk) count <= count + 1;
  initial begin
    if (!$test$plusargs("quiet"))
      $monitor("M %0t %0d %0d", $time, count[9], count[8] & count[9]);
    $fmonitor(32'h8000_0001, "F %0t %0d", $time, count[9]);
    #4000 $finish(0);
  end
endmodule

// EXPLAIN-NOT: process waits

// CHECK-DAG: M 0 0 0
// CHECK-DAG: F 0 0
// CHECK-DAG: M 1023 1 0
// CHECK-DAG: F 1023 1
// CHECK: M 1535 1 1
// CHECK-NOT: F 1535
// CHECK-DAG: M 2047 0 0
// CHECK-DAG: F 2047 0
// CHECK-DAG: M 3071 1 0
// CHECK-DAG: F 3071 1
// CHECK: M 3583 1 1
// CHECK-NOT: {{^[MF] }}

// DIAG: talos-signal-diagnostics {{.*}}periodic_preparations={{[1-9][0-9]? }}
