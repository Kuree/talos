// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The explicit clock samples n. The automatic task input always has its
// current value, including before the first tick (16.5.1, 16.9.3).
module native_sampled_explicit_clock_negative;
  bit clk;
  int n;
  task automatic show(input int offset);
    $display("%0d", $past(n + offset, 1, , @(posedge clk)));
  endtask
  always @(posedge clk) show(n + 10);
  initial repeat (3) begin
    #1 clk = 1;
    #1 clk = 0;
    n++;
  end
endmodule

// CHECK: 10
// CHECK-NEXT: 11
// CHECK-NEXT: 13
