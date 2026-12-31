// RUN: talos -O3 %s -o %t.native && %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.debug && %t.debug | FileCheck %s

// A second input in Inactive ties the first (30.5.3). In the pulse train
// the rejected low at 33 must leave the high at 30 live (30.7). A path to
// high impedance uses Table 30-2. The bits of a parallel path have their
// own clocks (30.4.5).
module paths(input wire a, b, p, z, input wire [1:0] d,
             output wire tied, pulse, triout, output wire [1:0] q);
  assign tied = a & b;
  assign pulse = p;
  assign triout = z;
  assign q = d;
  specify
    specparam PATHPULSE$p$pulse = 2;
    (a => tied) = 2;
    (b => tied) = 7;
    (p => pulse) = 10;
    (z => triout) = (7, 2);
    (d => q) = 6;
  endspecify
endmodule

module top;
  bit a, b, p, clk;
  logic z = 0;
  bit [1:0] d;
  wire tied, pulse, triout;
  wire [1:0] q;
  int n;
  paths u(a,b,p,z,d,tied,pulse,triout,q);
  always #5 clk = ~clk;
  always @(posedge clk) n <= n+1;
  initial begin #20 a=1; #0 b=1; end
  initial begin #20 p=1; #3 p=0; #1 p=1; #1 p=0; end
  initial begin #20 z='z; #15 z=1; #15 z='z; end
  initial begin #20 d=1; #2 d=3; #13 d=2; #2 d=0; end
  always @(tied) if ($time>14) $display("%0d tied=%b",$time,tied);
  always @(pulse) if ($time>14) $display("%0d pulse=%b",$time,pulse);
  always @(triout) if ($time>14) $display("%0d z=%b",$time,triout);
  always @(q) if ($time>14) $display("%0d q=%b",$time,q);
  initial begin #1001 $display("count=%0d", n); $finish(0); end
endmodule

// CHECK: 22 tied=1
// CHECK-NEXT: 26 q=01
// CHECK-NEXT: 27 z=z
// CHECK-NEXT: 28 q=11
// CHECK-NEXT: 30 pulse=1
// CHECK-NEXT: 35 pulse=0
// CHECK-NEXT: 41 q=10
// CHECK-NEXT: 42 z=1
// CHECK-NEXT: 43 q=00
// CHECK-NEXT: 52 z=z
// CHECK-NEXT: count=100
