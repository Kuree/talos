// RUN: talos -O0 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 24.3, 24.3.1, 24.7: a program declared inside a module is a
// program too. Its initial procedure runs in the Reactive region set, after
// the design's NBA, and once every initial procedure of every program has
// ended the simulation finishes, before the design's own timeout.
module top;
  logic clk = 0;
  int count = 0;
  always #5 clk = ~clk;
  always @(posedge clk) count <= count + 1;
  initial #100 begin
    $display("design timeout");
    $finish;
  end
  program nested;
    initial begin
      repeat (2) @(posedge clk);
      $display("nested done count=%0d at %0t", count, $time);
    end
  endprogram
endmodule

// CHECK: nested done count=2 at 15
// CHECK-NOT: design timeout
