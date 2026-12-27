// RUN: %talos -O3 --vpi=off --explain-scheduler --fallback-report=%t.json %s -o %t 2>&1 | FileCheck %s
// RUN: FileCheck %s --check-prefix=JSON < %t.json

// IEEE 1800-2023 9.7. A handle obtained during initialization can
// designate the parent of every process launched there.
// CHECK: no process of the design has code that the clock loop can run
// CHECK-NEXT: explain-empty-schedule.sv:[[#@LINE+6]]:{{[0-9]+}}: remark: {{.*}}process::self()
// CHECK-NOT: half
// JSON: "reason":"no-generated-executor"
// JSON-NEXT: "loc":"{{.*}}explain-empty-schedule.sv:[[#@LINE+3]]:{{[0-9]+}}"{{.*}}"reason":"startup-process-handle"
module top;
  function automatic process who();
    return process::self();
  endfunction
  process startup = who(), other;
  bit clk;
  always #5 clk = !clk;
  initial begin other = process::self(); #20; end
  int n;
  always_ff @(posedge clk) n <= n + 1;
  initial begin
    #2 $display("startup=%0d", startup != null);
    other.kill();
    #10 $display("%0d", n);
    $finish;
  end
endmodule
