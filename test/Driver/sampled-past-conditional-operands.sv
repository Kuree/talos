// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 16.5.1, 16.9.3: a sampled value function in a conditional
// statement takes the past values of the static variables and the current
// values of automatic variables and const casts, also in a stream, in another
// sampled value function and in the arguments of a function.
module top;
  bit clk;
  int n;
  always #2 clk = !clk;
  always @(negedge clk) n <= n + 1;

  function automatic int same(int value);
    return value;
  endfunction

  // At the tick k, counted from 0, n is k.
  always @(posedge clk) begin
    automatic int zero = 0;
    for (int i = 0; i < 2; i++)
      if (n[0])
        $display("%0d stream %0d", n, $past(int'({>>{n + i}})));
    if (n < 10) begin
      $display("%0d nested %0d %0d", n, $past($past(n + zero)),
               $past($past(n + zero, 2) + n));
      $display("%0d change %b %b", n, $past($rose(n + zero)),
               $past($stable(n / 2 + zero)));
      $display("%0d call %b %b", n, $rose(same(n + zero)),
               $rose(same(n + const'(n))));
    end
    if (n == 5) $finish(0);
  end
endmodule

// CHECK:      0 nested 0 0
// CHECK-NEXT: 0 change 0 1
// CHECK-NEXT: 0 call 0 0
// CHECK-NEXT: 1 stream 0
// CHECK-NEXT: 1 stream 1
// CHECK-NEXT: 1 nested 0 0
// CHECK-NEXT: 1 change 0 1
// CHECK-NEXT: 1 call 1 0
// CHECK-NEXT: 2 nested 0 1
// CHECK-NEXT: 2 change 1 1
// CHECK-NEXT: 2 call 0 0
// CHECK-NEXT: 3 stream 2
// CHECK-NEXT: 3 stream 3
// CHECK-NEXT: 3 nested 1 2
// CHECK-NEXT: 3 change 0 0
// CHECK-NEXT: 3 call 1 0
// CHECK-NEXT: 4 nested 2 4
// CHECK-NEXT: 4 change 1 1
// CHECK-NEXT: 4 call 0 0
// CHECK-NEXT: 5 stream 4
// CHECK-NEXT: 5 stream 5
// CHECK-NEXT: 5 nested 3 6
// CHECK-NEXT: 5 change 0 0
// CHECK-NEXT: 5 call 1 0
