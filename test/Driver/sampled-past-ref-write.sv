// RUN: talos --std=1800-2023 -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A forwarded ref changes both the clock enable and an input read
// inside the sampled function (13.5.2, 16.9.3).
module top;
  bit c, go = 1;
  int n, bias = 3;
  function automatic void update(ref bit b, ref int x);
    b = !b;
    x += 10;
  endfunction
  task automatic relay(ref int x);
    update(go, x);
  endtask
  function automatic int add(int x);
    return x + bias;
  endfunction
  always #2 c = !c;
  always @(negedge c) begin
    relay(bias);
    n++;
  end
  always @(posedge c)
    for (int i = 0; i < 1; i++)
      $display("%0d %0d", $past(n + i, 1, go), $past(add(i)));
  initial #27 $finish(0);
endmodule

// CHECK:      0 3
// CHECK-NEXT: 0 3
// CHECK-NEXT: 0 13
// CHECK-NEXT: 2 23
// CHECK-NEXT: 2 33
// CHECK-NEXT: 4 43
// CHECK-NEXT: 4 53
