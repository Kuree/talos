// RUN: %target_clang %target_pic -c %S/Inputs/vpi-internal-state.c \
// RUN:   -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 37.17: the variables of a module are the ones it declares.
// The first procedure gets a private live bit, the second a clocked-control
// phase slot, and the assertions private cells shared with their disable
// actors. Only the compiler declares these; VPI neither finds nor writes them.
// CHECK-NOT: fail
// CHECK-DAG: reg clk
// CHECK-DAG: reg rst
// CHECK-DAG: reg c
// CHECK-DAG: reg x
// CHECK-DAG: reg a
// CHECK: regs=5
// CHECK: x=0 a=2

module vpi_internal_state;
  import "DPI-C" context function void probe();
  logic clk = 0, rst = 1, c = 0, x = 0;
  logic [7:0] a = 0;
  always #5 clk = ~clk;
  always @(posedge clk) c = ~c;
  initial #12 rst = 0;
  assert property (@(posedge clk) disable iff (rst) c |-> ##1 !c)
    else $display("fail rise at %0t", $time);
  assert property (@(posedge clk) disable iff (rst) !c |-> ##1 c)
    else $display("fail fall at %0t", $time);
  initial begin
    @(c);
    x = 1;
  end
  initial begin
    @(posedge clk);
    a = 1;
    @(posedge clk);
    a = 2;
  end
  initial begin
    #22 x = 0;
    #8 probe();
    #22 $display("x=%b a=%0d", x, a);
    $finish;
  end
endmodule
