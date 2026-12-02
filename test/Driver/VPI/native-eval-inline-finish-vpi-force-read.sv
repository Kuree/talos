// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/native_eval_inline_finish_force.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --two-state --vpi=full --coverage=line %s %t.so -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2>&1
// RUN: FileCheck %s < %t.out

// IEEE 1800-2023 20.2, 9.2.3, 38.36.3: an owner that reads a variable a VPI
// force holds runs on its fine executor, which enters the final phase itself
// after the owner's inline $finish and then hands the schedule back to the
// runtime. The runtime still runs the final procedure, with the slot's NBAs
// uncommitted, on the state the owners wrote (coverage keeps the generated
// state planes apart from the runtime's), and the simulation exits normally.
// (The force is shared with native-eval-inline-finish-vpi-force.sv, so this
// design keeps its name.)
module native_eval_inline_finish_vpi_force;
  logic clk = 0;
  logic [7:0] cnt = 0, a = 0, d = 0, f = 0;
  always #5 clk = ~clk;
  always_ff @(posedge clk) cnt <= cnt + 8'd1;
  always @(posedge clk) begin
    a <= cnt;
    if (cnt == 8'd3 && f == 8'd9) begin
      d = 8'd5;
      $finish(0);
    end
  end
  always @(d) $display("woken d=%0d t=%0t", d, $time);
  final $display("final cnt=%0d a=%0d d=%0d f=%0d t=%0t", cnt, a, d, f, $time);
endmodule

// CHECK-NOT: woken
// CHECK-NOT: error:
// CHECK: final cnt=3 a=2 d=5 f=9 t=35
// CHECK: talos-signal-diagnostics
// CHECK-SAME: aot_node_executions={{[1-9][0-9]*}}
// CHECK-SAME: aot_fallbacks=0 aot_checkpoints=0
