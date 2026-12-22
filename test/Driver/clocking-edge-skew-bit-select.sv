// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A skew may name an edge of the clocking signal and a delay after it, also when
// the clocking event is an edge of one bit of a vector or has an iff condition
// (IEEE 1800-2023 14.3, 14.4). The clock bits rise at 10, 30, 50 and 70 and
// fall at 20, 40 and 60; d is the time.

// CHECK-DAG: 10 o4
// CHECK-DAG: 20 o1
// CHECK-DAG: 20 o3
// CHECK-DAG: 20 io
// CHECK-DAG: 21 ip
// CHECK-DAG: 22 o2
// CHECK-DAG: 30 c1 20
// CHECK-DAG: 30 c2 20
// CHECK-DAG: 30 c3 20 30
// CHECK-DAG: 30 c4 18
// CHECK-DAG: 30 v 20
// CHECK-DAG: 50 c1 40
// CHECK-DAG: 50 c2 40
// CHECK-DAG: 50 c3 40 50
// CHECK-DAG: 50 c4 38
// CHECK-DAG: 50 v 40
// CHECK-DAG: 70 c1 60
// CHECK-DAG: 70 c2 60
// CHECK-DAG: 70 c4 58
// CHECK-DAG: 70 v 60
// CHECK-NOT: 70 c3
// CHECK: end

interface ifc;
  bit [3:0] bus;
  int d;
  logic o, p;
  clocking cb @(posedge bus[2]);
    input negedge d;
    output negedge o;
    output negedge #1 p;
  endclocking
endinterface

module top;
  bit [7:0] bus;
  wire [7:0] w = bus;
  logic [3:0] lb;
  struct packed { logic [1:0] a; bit b; } s;
  int d;
  logic o1, o2, o3, o4;
  initial repeat (75) #1 d++;
  always #10 begin
    bus[3] = !bus[3];
    i.bus[2] = bus[3];
    lb[1] = bus[3];
    s.a[1] = bus[3];
  end
  always #3 bus[0] = !bus[0];
  ifc i ();
  virtual ifc v = i;
  assign i.d = d;
  clocking c1 @(posedge bus[3]);
    input negedge a = d;
    output negedge o1;
  endclocking
  clocking c2 @(posedge w[3]);
    input negedge #0 a = d;
    output negedge #2 o2;
  endclocking
  clocking c3 @(posedge lb[1] iff d < 60);
    input negedge a = d;
    input posedge b = d;
    output negedge o3;
  endclocking
  clocking c4 @(posedge s.a[1]);
    input negedge #2 a = d;
    output posedge o4;
  endclocking
  always @(c1) $display("%0t c1 %0d", $time, c1.a);
  always @(c2) $display("%0t c2 %0d", $time, c2.a);
  always @(c3) $display("%0t c3 %0d %0d", $time, c3.a, c3.b);
  always @(c4) $display("%0t c4 %0d", $time, c4.a);
  always @(v.cb) $display("%0t v %0d", $time, v.cb.d);
  always @(o1) $display("%0t o1", $time);
  always @(o2) $display("%0t o2", $time);
  always @(o3) $display("%0t o3", $time);
  always @(o4) $display("%0t o4", $time);
  always @(i.o) $display("%0t io", $time);
  always @(i.p) $display("%0t ip", $time);
  initial begin
    @(c1);
    c1.o1 <= 1;
    c2.o2 <= 1;
    c3.o3 <= 1;
    c4.o4 <= 1;
    v.cb.o <= 1;
    v.cb.p <= 1;
    #61;
    $display("end");
    $finish(0);
  end
endmodule
