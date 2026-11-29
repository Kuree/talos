// RUN: talos %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.6.3: disable fork ends the forked threads of a program's
// initial procedure as a kill ends them. With that procedure done too, no
// thread of the program is left, so the simulation finishes at once (24.3),
// before the module's late thread runs.

// CHECK-NOT: late
// CHECK: tb final t=1
// CHECK-NOT: late
program tb;
  initial begin
    fork
      #10 $display("child");
      @(posedge tb_top.never) $display("edge");
    join_none
    #1 disable fork;
  end
  final $display("tb final t=%0t", $time);
endprogram
module tb_top;
  logic never = 0;
  tb tb_i();
  initial #20 $display("late");
endmodule
