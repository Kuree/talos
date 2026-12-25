// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// $monitor displays its arguments when one of them changes value (IEEE 1800-2023
// 21.2.3). A NaN that stays in an aggregate is no change, a new one is; so is
// another event in it, and a change far inside a long array.

// CHECK: 0 s '{a:0, r:0.000000}
// CHECK-NEXT: 1 s '{a:0, r:nan}
// CHECK-NEXT: 3 s '{a:4, r:nan}
// CHECK-NEXT: 4 s '{a:4, r:0.000000}
// CHECK-NEXT: 6 q '{1.000000}
// CHECK-NEXT: 7 q '{nan}
// CHECK-NEXT: 9 q '{}
// CHECK-NEXT: 10 rr '{0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000}
// CHECK-NEXT: 11 rr '{0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, nan}
// CHECK-NEXT: 13 rr '{2.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, nan}
// CHECK-NEXT: 14 t '{a:1}
// CHECK-NEXT: 15 t '{r:nan}
// CHECK-NEXT: 17 t '{r:2.000000}
// CHECK-NEXT: 18 es '{a:0, e:event}
// CHECK-NEXT: 19 es '{a:0, e:event}
// CHECK-NEXT: 21 es '{a:0, e:null}
// CHECK-NEXT: 22 end

module top;
  typedef union tagged { int a; real r; } tagged_t;
  struct { int a; real r; } s;
  struct { int a; event e; } es;
  tagged_t t = tagged a 1;
  real q[$], rr[10:1];
  int z;
  event f;
  initial begin
    $monitor("%0t s %p", $time, s);
    #1 s.r = 0.0 / z;
    #1 s.r = s.r;
    #1 s.a = 4;
    #1 s.r = 0;
    #1 q.push_back(1.0);
    #1 $monitor("%0t q %p", $time, q);
    #1 q[0] = 0.0 / z;
    #1 q[0] = q[0];
    #1 q.delete();
    #1 $monitor("%0t rr %p", $time, rr);
    #1 rr[1] = 0.0 / z;
    #1 rr[1] = rr[1];
    #1 rr[10] = 2;
    #1 $monitor("%0t t %p", $time, t);
    #1 t = tagged r (0.0 / z);
    #1 t = tagged r (0.0 / z);
    #1 t = tagged r 2.0;
    #1 $monitor("%0t es %p", $time, es);
    #1 es.e = f;
    #1 es.e = f;
    #1 es.e = null;
    #1 $display("%0t end", $time);
    $finish(0);
  end
endmodule
