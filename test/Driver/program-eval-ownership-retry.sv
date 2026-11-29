// RUN: talos -O3 --vpi=full --mlir-timing %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 24.3.1: a program thread reads a design value through a
// task with an output formal, in the Reactive region after the design's NBA.
// With VPI the task keeps its own activation, which leaves a convergence
// group without a generated owner only after the static NBA lowering; the
// design is compiled again with the generic scheduler instead of failing.
module top;
  logic clk = 0;
  int count = 0;
  always #5 clk = ~clk;
  always @(posedge clk) count <= count + 1;
  initial #40 $finish;
  tb tb_i();
endmodule

program tb;
  wire pclk;
  assign pclk = top.clk;
  task automatic t(input int c, output int o);
    o = c;
  endtask
  initial begin
    int o;
    forever begin
      @(posedge pclk);
      t(top.count, o);
      $display("tb saw %0d at %0t", o, $time);
    end
  end
endprogram

// PLAN: note: partial eval ownership failed after static NBA lowering; compiling again with the generic scheduler
// CHECK: tb saw 1 at 5
// CHECK-NEXT: tb saw 2 at 15
// CHECK-NEXT: tb saw 3 at 25
// CHECK-NEXT: tb saw 4 at 35
