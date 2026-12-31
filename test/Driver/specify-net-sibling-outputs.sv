// RUN: talos -O3 %s -o %t.native && %t.native 2>&1 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc 2>&1 | FileCheck %s

// Each module drives the shared wire after its own path, and the wire resolves
// what the modules drive (28.12, 30.6). A path of the module around them starts
// from that value. Two outputs of one module on one wire also have a path each.
// CHECK: 22 shared=x
// CHECK-NEXT: 23 twin=1
// CHECK-NEXT: 25 nested=1
// CHECK-NEXT: 26 shared=1
// CHECK-NEXT: 29 outer=1
// CHECK-NEXT: 42 shared=x
// CHECK-NEXT: 43 twin=0
// CHECK-NEXT: 45 nested=0
// CHECK-NEXT: 46 shared=0
// CHECK-NEXT: 49 outer=0

`timescale 1ns/1ns
module fast(input wire a, output wire y);
  assign y = a;
  specify (a => y) = 2; endspecify
endmodule
module slow(input wire a, output wire y);
  assign y = a;
  specify (a => y) = 6; endspecify
endmodule
// Both paths start at the change of `a`, and the longer one decides (30.6).
module nested(input wire a, output wire y);
  fast u(a, y);
  specify (a => y) = 5; endspecify
endmodule
module outer(input wire a, output wire y);
  slow u(a, y);
  specify (a => y) = 9; endspecify
endmodule
module twin(input wire a, output wire [1:0] y);
  assign y = {1'bz, a};
  specify
    (a => y[0]) = 3;
    (a => y[1]) = 9;
  endspecify
endmodule
module top;
  logic a = 0;
  wire shared, n, o, t;
  fast f(a, shared);
  slow s(a, shared);
  nested x(a, n);
  outer z(a, o);
  twin w(a, {t, t});
  always @(t) if ($time >= 20) $display("%0d twin=%b", $time, t);
  always @(shared) if ($time >= 20) $display("%0d shared=%b", $time, shared);
  always @(n) if ($time >= 20) $display("%0d nested=%b", $time, n);
  always @(o) if ($time >= 20) $display("%0d outer=%b", $time, o);
  initial begin
    #20 a = 1;
    #20 a = 0;
  end
endmodule
