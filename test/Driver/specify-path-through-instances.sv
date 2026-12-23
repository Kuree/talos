// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A module path delays an output that an instance in the module drives, where
// the compiler refused it (IEEE 1800-2023 30.4.1, 30.6).
module inv(input a, output y);
  assign y = ~a;
endmodule
module and2(input a, b, output y);
  and (y, a, b);
endmodule
module slow(input a, output y);
  assign y = a;
  specify (a => y) = 2; endspecify
endmodule

module chain(input a, output y);
  wire w;
  inv first(a, w);
  inv second(w, y);
  specify (a => y) = (3, 5); endspecify
endmodule
module gate(input a, b, output y);
  and2 child(a, b, y);
  specify
    (a => y) = 2;
    (b => y) = 4;
  endspecify
endmodule
module nested(input a, output y);
  slow child(a, y);
  specify (a => y) = 7; endspecify
endmodule

module top;
  reg a = 0, b = 0;
  wire c, g, n, shared;
  chain u0(a, c);
  gate u1(a, b, g);
  nested u2(a, n);
  // The path does not delay the driver outside of the module.
  gate u3(a, 1'b1, shared);
  assign shared = b ? 1'b1 : 1'bz;
  always @(c) $display("%0t c=%b", $time, c);
  always @(g) $display("%0t g=%b", $time, g);
  always @(n) $display("%0t n=%b", $time, n);
  always @(shared) $display("%0t shared=%b", $time, shared);
  // CHECK: 2 g=0
  // CHECK: 5 c=0
  // CHECK: 7 n=0
  // CHECK-NEXT: 20 shared=x
  // CHECK-DAG: 42 g=1
  // CHECK-DAG: 42 shared=1
  // CHECK: 43 c=1
  // CHECK-NEXT: 47 n=1
  // CHECK-NEXT: 64 g=0
  // CHECK-NEXT: 82 shared=0
  // CHECK-NEXT: 85 c=0
  // CHECK-NEXT: 87 n=0
  initial begin
    #20 b = 1;
    #20 a = 1;
    #20 b = 0;
    #20 a = 0;
    #20 $finish(0);
  end
endmodule
