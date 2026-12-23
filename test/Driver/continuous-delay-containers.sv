// The delay of a continuous assignment also applies to a string, a queue, a
// dynamic or associative array, a class handle, and an array or structure that
// holds one. A value that changes again before the delay has passed is not
// assigned, and a force in the meantime hides the value that is (IEEE
// 1800-2023 10.3.3, 10.6.2).
// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

`timescale 1ns/100ps
typedef struct { int n; string s; int q[$]; } pair_t;
class Box; int w[]; function new(int i); w = new[1000]; w[0] = i; endfunction endclass
module child(input var int q[$], input var string s, output var int oq[$], output var string os);
  assign #2 oq = q;
  assign #2 os = s;
endmodule
module top;
  int a[$], b[$], d[], e[], m[int], n[int], o[$];
  string s, t, u, st[2], su[2], os;
  pair_t p, r;
  Box c, f, g;
  real dly = 4.5;
  assign #5 b = a;
  assign #5 t = s;
  assign #5 e = d;
  assign #5 n = m;
  assign #5 r = p;
  assign #5 su = st;
  assign #5 f = c;
  assign #(dly) u = s;
  child k(a, s, o, os);
  always @(t) $display("%0t t=%s", $time, t);
  always @(u) $display("%0t u=%s", $time, u);
  task show; $display("%0t: %p %s %s %p %p %p %p %p %0d", $time, b, t, os, o, e, n, r, su, f == null ? -1 : f.w[0]); endtask
  task use_memory; for (int i = 0; i < 20000; i++) g = new(i); endtask
  initial begin
    #10 a = '{1}; s = $sformatf("s%0d", 1); d = '{1}; m[1] = 1; p = '{1, "p", '{1}}; st[0] = "x"; c = new(7);
    #1 use_memory;
    #3 show;
    #2 show;
    // retrigger before the delay: 20 -> 23 -> assigned at 28
    #4 a = '{2, 2}; s = "two"; d = '{2, 2}; m[1] = 2;
    #3 a = '{3, 3, 3}; s = "three"; d[0] = 3; m[2] = 3; p.q.push_back(4); st[1] = "y";
    #4 show;
    #2 show;
    // pulse back to the assigned value: nothing happens
    #11 a.push_back(9); s = "pulse";
    #2 void'(a.pop_back()); s = "three";
    #10 show;
    // the same value again leaves the schedule
    #8 s = "four";
    #2 s = {"fo", "ur"};
    #4 show;
    // force during the delay
    #4 s = "five"; a = '{5};
    #2 force t = "forced"; force b = '{0};
    #6 show; use_memory;
    release t; release b;
    #1 show;
    // force and release before the delay
    #1 s = "six"; a = '{6};
    #1 force t = "f2"; force b = '{0};
    #2 release t; release b;
    #1 show;
    #2 show;
    dly = 9; s = "seven";
    #400 $finish(0);
  end
  // A value that returns before the delay has passed assigns nothing, also where
  // a dynamic array changes in place.
  int dq[$], dr[$], dm[int], dn[int], dd[], de[];
  assign #4 dr = dq;
  assign #4 dn = dm;
  assign #4 de = dd;
  always @(dr.size()) $display("%0t dr=%p", $time, dr);
  initial begin
    #200 dq = '{1}; dm[1] = 1; dd = '{1, 2};
    #10 dq.push_back(2); dm[2] = 2; dd[0] = 5;
    #2 void'(dq.pop_back()); dm.delete(2); dd[0] = 1;
    #6 $display("%0t: %p %p %p", $time, dr, dn, de);
    #2 dm[1] = 2; dd[1] = 7; dq[0] = 3;
    #3 dm[3] = 3;
    #2 $display("%0t: %p %p %p", $time, dr, dn, de);
    #3 $display("%0t: %p", $time, dn);
  end
  // Patterns, elements, members and streams.
  struct { string s; int i; } x;
  string s2, arr[2];
  int i2;
  byte bytes[$];
  logic [15:0] word = 16'h4142;
  assign #4 '{s2, i2} = x;
  assign #3 arr[1] = x.s;
  assign #4 {>>{bytes}} = word;
  initial begin
    #300 x = '{"a", 1}; word = 16'h4344;
    #2 $display("%0t: [%s] %0d [%s] %p", $time, s2, i2, arr[1], bytes);
    #1.5 $display("%0t: [%s] %0d [%s] %p", $time, s2, i2, arr[1], bytes);
    #1 $display("%0t: [%s] %0d [%s] %p", $time, s2, i2, arr[1], bytes);
  end
  // CHECK: 140: '{}  s1 '{1} '{} '{} '{n:0, s:"", q:'{}} '{"", ""} -1
  // CHECK-NEXT: 150 u=s1
  // CHECK-NEXT: 150 t=s1
  // CHECK-NEXT: 160: '{1} s1 s1 '{1} '{1} '{1:1} '{n:1, s:"p", q:'{1}} '{"x", ""} 7
  // CHECK-NEXT: 270: '{1} s1 three '{3, 3, 3} '{1} '{1:1} '{n:1, s:"p", q:'{1}} '{"x", ""} 7
  // CHECK-NEXT: 280 u=three
  // CHECK-NEXT: 280 t=three
  // CHECK-NEXT: 290: '{3, 3, 3} three three '{3, 3, 3} '{3, 2} '{1:2, 2:3} '{n:1, s:"p", q:'{1, 4}} '{"x", "y"} 7
  // CHECK-NEXT: 520: '{3, 3, 3} three three '{3, 3, 3} '{3, 2} '{1:2, 2:3} '{n:1, s:"p", q:'{1, 4}} '{"x", "y"} 7
  // CHECK-NEXT: 650 u=four
  // CHECK-NEXT: 650 t=four
  // CHECK-NEXT: 660: '{3, 3, 3} four four '{3, 3, 3} '{3, 2} '{1:2, 2:3} '{n:1, s:"p", q:'{1, 4}} '{"x", "y"} 7
  // CHECK-NEXT: 720 t=forced
  // CHECK-NEXT: 750 u=five
  // CHECK-NEXT: 780: '{0} forced five '{5} '{3, 2} '{1:2, 2:3} '{n:1, s:"p", q:'{1, 4}} '{"x", "y"} 7
  // CHECK-NEXT: 780 t=five
  // CHECK-NEXT: 790: '{5} five five '{5} '{3, 2} '{1:2, 2:3} '{n:1, s:"p", q:'{1, 4}} '{"x", "y"} 7
  // CHECK-NEXT: 810 t=f2
  // CHECK-NEXT: 830 t=five
  // CHECK-NEXT: 840: '{5} five six '{6} '{3, 2} '{1:2, 2:3} '{n:1, s:"p", q:'{1, 4}} '{"x", "y"} 7
  // CHECK-NEXT: 850 u=six
  // CHECK-NEXT: 850 t=six
  // CHECK-NEXT: 860: '{6} six six '{6} '{3, 2} '{1:2, 2:3} '{n:1, s:"p", q:'{1, 4}} '{"x", "y"} 7
  // CHECK-NEXT: 910 t=seven
  // CHECK-NEXT: 950 u=seven
  // CHECK-NEXT: 2040 dr='{1}
  // CHECK-NEXT: 2180: '{1} '{1:1} '{1, 2}
  // CHECK-NEXT: 2250: '{3} '{1:1} '{1, 7}
  // CHECK-NEXT: 2280: '{1:2, 3:3}
  // CHECK-NEXT: 3020: [] 0 [] '{65, 66}
  // CHECK-NEXT: 3040: [] 0 [a] '{65, 66}
  // CHECK-NEXT: 3050: [a] 1 [a] '{67, 68}
endmodule
