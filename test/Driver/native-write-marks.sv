// RUN: talos --vpi=off -O3 --debug-check-wakeups %s -o %t && env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s
// RUN: talos --vpi=off -O0 --two-state --debug-check-wakeups %s -o %t.two && env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.two 2>&1 | FileCheck %s
// RUN: talos --vpi=off --native-scheduler=generic -emit-llvm %s -o - | FileCheck %s --check-prefix=GENERIC

// RUN: talos --vpi=off -O3 -DNO_OBSERVER -emit-llvm %s -o - | FileCheck %s --check-prefix=SHARED
// RUN: talos --vpi=off -O3 -DFORWARD -emit-llvm %s -o - | FileCheck %s --check-prefix=FORWARDED

// SHARED-NOT: __talos_state_marks
// SHARED: call i32 @talos_rt_v1_native_state_bind_shared
// SHARED-NOT: __talos_state_marks
// FORWARDED-NOT: __talos_state_marks
// FORWARDED: call i32 @talos_rt_v1_scheduler_install_aot
// FORWARDED-NOT: __talos_state_marks

// The runtime observes an indexed NBA in a separate image. Capture the
// destination before n changes (IEEE 1800-2023 4.9.4). The observer is the
// disable condition of `watched`, whose attempts last until the next tick.
// CHECK-DAG: n=32 hits=28 word=0000f012
// CHECK-DAG: talos-range-sync ranged={{[1-9][0-9]*}} whole=1 open=0 overflow=0
// GENERIC-NOT: __talos_state_marks
// GENERIC: define {{.*}}@main(
// GENERIC-NOT: __talos_state_marks
module top;
  bit clk, rst;
  bit [31:0] mem[0:4095];
  int n, hits, limit;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    mem[n[11:0]] <= n ^ 32'hf00d;
    rst <= (n[2:0] == 2);
    n <= n + 1;
  end
`ifndef NO_OBSERVER
`ifdef FORWARD
  wire reset = rst;
  assert property (@(posedge clk) disable iff (reset) n >= 0) hits++;
  watched: assert property (@(posedge clk) disable iff (reset) 1 |=> 1);
`else
  assert property (@(posedge clk) disable iff (rst) n >= 0) hits++;
  watched: assert property (@(posedge clk) disable iff (rst) 1 |=> 1);
`endif
`endif
  initial begin
    if (!$value$plusargs("max_cycles=%d", limit)) limit = 32;
    #(10*limit+2);
    $display("n=%0d hits=%0d word=%h", n, hits, mem[(n-1)&4095]);
    $finish;
  end
endmodule
