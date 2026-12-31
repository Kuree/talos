// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=IR

// Distinct words on both sides of the changing arguments keep their values.
// A repeated assignment and a change undone within the step are silent (21.2.3).
interface Bus;
  logic [7:0] bits = 0;
endinterface
module top;
  Bus bus();
  virtual Bus v = bus;
  longint a = 1, b = 3, c = 5, d = 7, e = 9, f = 11, g = 13, h = 15, i = 17;
  logic [63:0] j = 2, k = 4, l = 6, m = 8, n = 10, o = 12, p = 14, q = 16;
  int pair[2] = '{2, 3};
  struct { int x; int y; } point = '{4, 5};

  initial begin
    $monitor("%0d | %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0h %0d | %p %p %b",
             $time, a,j,b,k,c,l,d,m,e,n,f,o,g,p,h,q,i, pair,point,
             $sampled(v.bits[7]));
    #1 q[3:0] = 'x;
    #1 q[3:0] = 'x;
    #1 q[3:0] = 'z;
    #1 i = 19;
    #1 pair[1] = 7;
    #1 point.y = 6;
    #1 point.y = 6;
    #1 bus.bits[7] = 1;
    #1;
    #1 j = 99;
    #0 j = 2;
    #1 $finish(0);
  end
endmodule

// IR: simulation.monitor.changed values({{.*}} : i64, !simulation.logic<64>, i64, !simulation.logic<64>
// IR: simulation.suspend.observe {{.*}} : !simulation.observer<i1>, !simulation.observer<i1>, i1, i1{{$}}

// CHECK:      0 | [[PREFIX:1 2 3 4 5 6 7 8 9 10 11 12 13 14 15]] 10 17 | '{2, 3} '{x:4, y:5} 0
// CHECK-NEXT: 1 | [[PREFIX]] 1x 17 | '{2, 3} '{x:4, y:5} 0
// CHECK-NEXT: 3 | [[PREFIX]] 1z 17 | '{2, 3} '{x:4, y:5} 0
// CHECK-NEXT: 4 | [[PREFIX]] 1z 19 | '{2, 3} '{x:4, y:5} 0
// CHECK-NEXT: 5 | [[PREFIX]] 1z 19 | '{2, 7} '{x:4, y:5} 0
// CHECK-NEXT: 6 | [[PREFIX]] 1z 19 | '{2, 7} '{x:4, y:6} 0
// CHECK-NEXT: 9 | [[PREFIX]] 1z 19 | '{2, 7} '{x:4, y:6} 1
// CHECK-NOT:  {{.}}
