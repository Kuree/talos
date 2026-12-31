// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --vpi=full %s -o %t.vpi
// RUN: %t.vpi | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 7.12.3, 11.4.14.2, 16.5.1, 16.9.3: nested histories with
// matching explicit clocks or gates and pure-read calls in conditional
// statements keep past values of static inputs and substitute automatic ones.
module top;
  bit c;
  int n;
  bit en = 1;
  bit tog = 1;
  int bias = 3;
  int step_bias = 3;

  always #2 c = !c;
  always @(negedge c) begin
    n <= n + 1;
    tog <= !tog;
    step_bias <= step_bias + 10;
  end

  function automatic int f_stream(int x);
    return int'({>>{x}}) + 1;
  endfunction

  function automatic int f_sum(int x);
    int a[2];
    a[0] = 1;
    a[1] = x;
    return a.sum();
  endfunction

  function automatic int f_const_bias(int x);
    return x + bias;
  endfunction

  function automatic int f_var_bias(int x);
    return x + step_bias;
  endfunction

  always @(posedge c) begin
    for (int i = 0; i < 1; i++) begin
      $display("%0d %0d %0d %0d %0d %0d %0d %0d %0d %0d",
               $past($past(n + i, 1, , @(posedge c))),
               $past($past(n + i, 1, , @(posedge c)), 1, , @(posedge c)),
               $past($past(n + i, 1, en)),
               $past($past(n + i), 1, en),
               $past($past(n + i, 1, tog), 1, tog),
               $past(f_stream(n + i)),
               $past(f_sum(n + i)),
               $rose(f_stream(n + i)),
               $past(f_const_bias(n + i)),
               $past(f_var_bias(n + i)));
    end
  end

  initial #31 $finish(0);
endmodule

// CHECK:      0 0 0 0 0 1 1 0 3 3
// CHECK-NEXT: 0 0 0 0 0 1 1 0 3 3
// CHECK-NEXT: 0 0 0 0 0 2 2 1 4 14
// CHECK-NEXT: 1 1 1 1 0 3 3 0 5 25
// CHECK-NEXT: 2 2 2 2 0 4 4 1 6 36
// CHECK-NEXT: 3 3 3 3 2 5 5 0 7 47
// CHECK-NEXT: 4 4 4 4 2 6 6 1 8 58
// CHECK-NEXT: 5 5 5 5 4 7 7 0 9 69
