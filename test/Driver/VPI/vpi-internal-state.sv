// RUN: %target_clang %target_pic -c %S/Inputs/vpi-internal-state.c \
// RUN:   -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 37.17: the variables of a module are the ones it declares.
// The first procedure gets a private live bit and the second a clocked-control
// phase slot. Only the compiler declares these; VPI does not find them.
// CHECK-DAG: reg clk
// CHECK-DAG: reg c
// CHECK-DAG: reg x
// CHECK-DAG: reg a
// CHECK: regs=4

module vpi_internal_state;
  import "DPI-C" context function void probe();
  logic clk = 0, c = 0, x = 0;
  logic [7:0] a = 0;
  always #5 clk = ~clk;
  always @(posedge clk) c = ~c;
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
    #22 $finish;
  end
endmodule
