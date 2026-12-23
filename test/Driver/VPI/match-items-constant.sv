// RUN: %target_clang %target_pic -c %S/Inputs/match-items-constant.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 --execution-tier=native %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

// A constant with match items is an operand of a sequence operator, where the
// compiler refused the design (IEEE 1800-2023 16.10, 37.54).
module top;
  import "DPI-C" context function void walk();
  bit clk;
  int n;
  sequence s;
    int x;
    @(posedge clk) (1, x = n) ##1 n == x + 1;
  endsequence
  // CHECK: vpiOperation cycle delay 1
  // CHECK-NEXT: vpiConstant value 1 items 1
  // CHECK-NEXT: vpiOperation value 0 items 0
  c: cover property (s) $display("covered %0t", $time);
  always #5 clk = ~clk;
  always @(posedge clk) n = n + 1;
  // CHECK: covered 15
  // CHECK-NEXT: covered 25
  initial begin
    walk();
    #30 $finish(0);
  end
endmodule
