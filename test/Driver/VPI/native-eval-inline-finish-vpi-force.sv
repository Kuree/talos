// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/native_eval_inline_finish_force.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full --coverage=line %s %t.so -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2>&1
// RUN: FileCheck %s < %t.out

// IEEE 1800-2023 20.2, 9.2.3, 38.36.3: while a VPI force is active the
// generated schedule runs through transient handoffs, in which the runtime
// scheduler calls the eval coordinator. An owner's inline $finish there ends
// the time slot as on every other route: the process its blocking write would
// wake never runs, its NBA and the counter's are never committed, and the
// final procedure runs before the simulation exits normally. Coverage keeps
// the generated state planes apart from the runtime's, so the final procedure
// must see the state the generated owners wrote.
module native_eval_inline_finish_vpi_force;
  logic clk = 0;
  logic [7:0] cnt = 0, a = 0, d = 0, f = 0;
  always #5 clk = ~clk;
  always_ff @(posedge clk) cnt <= cnt + 8'd1;
  always @(posedge clk) begin
    a <= cnt;
    if (cnt == 8'd3) begin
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
// CHECK-SAME: aot_fallbacks=0 aot_checkpoints=0
// CHECK-SAME: eval_dispatches={{[1-9][0-9]*}} periodic_preparations=0
