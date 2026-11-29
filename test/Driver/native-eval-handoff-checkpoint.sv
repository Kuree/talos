// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib -DTOP='"native_eval_handoff_checkpoint"' %S/Inputs/native_eval_handoff_force.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full %s %t.so -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2>&1
// RUN: FileCheck %s < %t.out

// IEEE 1800-2023 4.5, 9.4.2: while a VPI force holds the calendar, the
// runtime scheduler calls the generated coordinator. An owner that needs a
// runtime checkpoint (here for a string) still runs at each of its events:
// the coordinator's runtime entry queues the checkpoint, which the runtime
// then executes.
module native_eval_handoff_checkpoint;
  logic clk = 0;
  logic [7:0] cnt = 0, a = 0, d = 0, f = 0;
  string text;
  always #5 clk = ~clk;
  always_ff @(posedge clk) cnt <= cnt + 8'd1;
  always @(negedge clk) begin
    text = $sformatf("%0d", cnt);
    d = text.len() + cnt;
  end
  always @(d) $display("d=%0d t=%0t", d, $time);
  initial #36 $finish;
  final $display("final cnt=%0d d=%0d", cnt, d);
endmodule

// CHECK: d=2 t=10
// CHECK-NEXT: d=3 t=20
// CHECK-NEXT: d=4 t=30
// CHECK-NEXT: final cnt=4 d=4
// CHECK: aot_checkpoints={{[1-9]}}
