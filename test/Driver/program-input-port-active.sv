// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 23.3.3, 24.3.1, 24.3.2: a program's input port is a
// continuous assignment from the design object connected to it, which the
// design side drives, so it settles in the Active region set. The program's
// threads, which run in the Reactive region set after the design's NBA, read
// the updated value through the port, as through a hierarchical reference.
module top;
  logic clk = 0;
  int count = 0;
  always #5 clk = ~clk;
  always @(posedge clk) count <= count + 1;
  initial #20 $finish;
  tb tb_i(.clk(clk), .count(count));
endmodule

program tb(input logic clk, input int count);
  initial begin
    @(posedge clk);
    $display("port=%0d hier=%0d at %0t", count, top.count, $time);
    @(posedge clk);
    $display("port=%0d hier=%0d at %0t", count, top.count, $time);
  end
endprogram

// CHECK: port=1 hier=1 at 5
// CHECK-NEXT: port=2 hier=2 at 15
