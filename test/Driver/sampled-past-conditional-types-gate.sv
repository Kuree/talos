// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.9.3: $past history belongs to the clock, not the call
// site, for real values, unpacked elements, and expression gates.
module top;
  typedef struct { int x; } box_t;
  bit clk;
  int d;
  real r;
  int a[2];
  box_t s;
  always #5 clk = !clk;

  always @(posedge clk) begin
    if (d == 3 || d == 5)
      $display("cond %0d %0.1f %0d %0d", $past(d), $past(r), $past(a[1]),
               $past(s.x));
    if (d >= 2 && d <= 4)
      $display("gate %0d", $past(d, 1, d[0]));
  end

  initial begin
    #2; d = 1; r = 1.0; a[1] = 10; s.x = 100;
    #10; d = 2; r = 2.0; a[1] = 20; s.x = 200;
    #10; d = 3; r = 3.0; a[1] = 30; s.x = 300;
    #10; d = 4; r = 4.0; a[1] = 40; s.x = 400;
    #10; d = 5; r = 5.0; a[1] = 50; s.x = 500;
    #10; $finish(0);
  end
endmodule

// CHECK: gate 1
// CHECK-NEXT: cond 2 2.0 20 200
// CHECK-NEXT: gate 1
// CHECK-NEXT: gate 3
// CHECK-NEXT: cond 4 4.0 40 400
