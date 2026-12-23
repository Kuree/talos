// A #0 clocking input that names an input of another clocking block samples
// the value that this clocking event gives that input (IEEE 1800-2023 14.13),
// whatever the clocking events of the blocks are and however many blocks are
// in between. Its change wakes a process that finds the other samples updated.
// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

module top;
  logic clk = 0, en = 1;
  int d = 0;
  always begin
    #5 clk = 1;
    #5 clk = 0;
  end
  always #1 if ($time % 10 != 5) d = $time;

  clocking source @(posedge clk iff en); input d; endclocking
  clocking first @(posedge clk);
    input #0 x = source.d;
    input old = source.d;
  endclocking
  clocking second @(posedge clk);
    input #0 y = first.x;
    input #0 sum = first.x + source.d;
  endclocking
  clocking third @(posedge clk iff en); input #0 z = second.y; endclocking

  always @(first.x) $display("x %0d %0d %0d", first.x, second.y, third.z);
  always @(second.y) $display("y %0d %0d %0d", first.x, second.y, third.z);
  always @(first)
    $display("event %0d %0d %0d %0d %0d", first.x, first.old, second.y,
             second.sum, third.z);
  initial #20 $finish(0);
endmodule

// CHECK-DAG: x 4 4 4
// CHECK-DAG: y 4 4 4
// CHECK: event 4 0 4 8 4
// CHECK-DAG: x 14 14 14
// CHECK-DAG: y 14 14 14
// CHECK: event 14 4 14 28 14
