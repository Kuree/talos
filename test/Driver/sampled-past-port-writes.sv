// RUN: talos --std=1800-2023 -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A virtual interface can write through its ref port. A stream target
// also writes its elements. The input has no declaration initializer,
// so its default sampled value is zero (25.9, 11.4.14.3, 16.5.1).
interface enables(ref bit en);
endinterface

module reader(input bit c, input int data);
  int n;
  bit a = 1, b = 1;
  enables bus(a);
  virtual enables v;
  initial v = bus;

  function automatic int add(int i);
    return i + data;
  endfunction

  always @(negedge c) begin
    n++;
    v.en = !v.en;
    {>>{b}} = !b;
  end
  always @(posedge c)
    for (int i = 0; i < 1; i++)
      $display("%0d %0d %0d", $past(n, 1, a), $past(n, 1, b), $past(add(i)));
endmodule

module top;
  bit c;
  int data = 3;
  reader r(c, data);
  always #2 c = !c;
  always @(negedge c) data++;
  initial #27 $finish(0);
endmodule

// CHECK:      0 0 0
// CHECK-NEXT: 0 0 3
// CHECK-NEXT: 0 0 4
// CHECK-NEXT: 2 2 5
// CHECK-NEXT: 2 2 6
// CHECK-NEXT: 4 4 7
// CHECK-NEXT: 4 4 8
