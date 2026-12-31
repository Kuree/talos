// RUN: talos --std=1800-2023 -O3 %s -o %t
// RUN: %t | FileCheck %s

// A static observer can retain the value of a dynamic array element for
// an explicit clock outside the enclosing procedure (16.5.1, 16.9.3).
module top;
  bit clk, other;
  bit mem[] = '{0};
  int passes, failures;

  always @(posedge clk)
    $display("prior %b", $past(mem[0], , , @(posedge other)));
  check_prior: assert property (@(posedge clk)
      $past(mem[0], , , @(posedge other))) passes++; else failures++;

  initial begin
    #1 mem[0] = 1;
    #1 other = 1;
    #1 clk = 1;
    #1 mem[0] = 0;
    #1 $display("changed %b", $changed(mem[0], @(posedge other)));
    $display("checks %0d %0d", passes, failures);
  end
endmodule

// CHECK: prior 1
// CHECK-NEXT: changed 1
// CHECK-NEXT: checks 1 0
