// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib -DTOP='"native_eval_handoff_release_coverage"' -DRELEASE_AT=23 %S/Inputs/native_eval_handoff_force.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full --coverage=line %s %t.so -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 4.5, 38.36.3: while a VPI force holds the calendar, the
// runtime scheduler calls the generated coordinator, whose owners write the
// generated state planes. Coverage keeps the runtime's planes apart from
// those, so the runtime takes the generated writes over after each call: when
// the release ends the handoff, the counter goes on from its value, and the
// end of simulation reads the final state; the released variable keeps its
// forced value (10.6.2).
module native_eval_handoff_release_coverage;
  logic clk = 0;
  logic [7:0] cnt = 0, a = 0, d = 0, f = 0;
  always #5 clk = ~clk;
  always_ff @(posedge clk) cnt <= cnt + 8'd1;
  always @(posedge clk) a <= cnt;
  always @(cnt) $display("cnt=%0d a=%0d t=%0t", cnt, a, $time);
  initial #66 $finish;
  final $display("final cnt=%0d a=%0d", cnt, a);
endmodule

// CHECK: cnt=2 a=1 t=15
// CHECK-NEXT: release t=23
// CHECK-NEXT: cnt=3 a=2 t=25
// CHECK: cnt=7 a=6 t=65
// CHECK: final cnt=7 a=6
// CHECK-NEXT: eos t=66 cnt=7 a=6 d=0 f=9
