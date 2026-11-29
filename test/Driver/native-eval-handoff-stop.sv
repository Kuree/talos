// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib -DTOP='"native_eval_handoff_stop"' %S/Inputs/native_eval_handoff_force.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full %s %t.so -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 20.2, 9.2.3, 38.36.3: while a VPI force holds the calendar,
// an owner whose $stop needs a runtime checkpoint still runs when its count
// is reached. In batch mode the $stop enters and leaves the interactive mode
// and ends the simulation; the final procedure then runs once.
module native_eval_handoff_stop;
  logic clk = 0;
  logic [7:0] cnt = 0, a = 0, d = 0, f = 0;
  always #5 clk = ~clk;
  always_ff @(posedge clk) cnt <= cnt + 8'd1;
  always @(posedge clk) begin
    a <= cnt;
    if (cnt == 8'd3) begin
      d = 8'd5;
      $stop(0);
    end
  end
  initial #200 $finish;
  final $display("final cnt=%0d a=%0d d=%0d t=%0t", cnt, a, d, $time);
endmodule

// CHECK: enter-interactive t=35 cnt=3 a=2 d=5 f=9
// CHECK-NEXT: exit-interactive t=35 cnt=3 a=2 d=5 f=9
// CHECK-NEXT: final cnt=3 a=2 d=5 t=35
// CHECK-NEXT: eos t=35 cnt=3 a=2 d=5 f=9
