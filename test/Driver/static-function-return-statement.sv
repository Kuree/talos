// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A return statement with a value overrides the value of the implicit variable
// of a static function (IEEE 1800-2023 13.4.1), which keeps it after the call
// (13.4.2). Other code reads it there, and a call that ends without a value
// returns it. A return in a production of a randsequence is not one of the
// function (18.17.6).
// CHECK: f 12 12
// CHECK-NEXT: only 13 13 comb 5 6
// CHECK-NEXT: only 9 9 comb 5 0
// CHECK-NEXT: keep 5
// CHECK-NEXT: count 3
// CHECK-NEXT: blank 9
// CHECK-NEXT: seen 2
// CHECK-NEXT: s4 s4
// CHECK-NEXT: 4 q
// CHECK-NEXT: 4 5
// CHECK-NEXT: 3
// CHECK-NEXT: 2.5
// CHECK-NEXT: 5
// CHECK-NEXT: 120 120
// CHECK-NEXT: 5 5
// CHECK-NEXT: 12 12
// CHECK-NEXT: 7 7
// CHECK-NEXT: strobe 8
// CHECK-NEXT: 7 4 3 7
// CHECK-NEXT: 6 50 7 6
// CHECK-NEXT: 9 9
// CHECK-NEXT: 103 1
package p; function int pf(input int x); return x*3; endfunction endpackage
interface bus; function int bf(input int x); bf=1; if (x>2) return x+100; endfunction endinterface
module top;
  typedef struct { int a; string s; } rec;
  typedef int pair[2];
  typedef int que[$];
  class C; int v; function new(int i); v=i; endfunction endclass
  bus b0(), b1();
  int r, seen, y, a, z, q;
  function int f(input int x); f=x+2; return x*2; endfunction
  function int only(input int x); return x+8; endfunction
  function int keep(input int x); if (x != 0) return x; endfunction
  function int count(); return count + 1; endfunction
  function int blank(); endfunction
  function int watched(input int x); return x*5; endfunction
  function int comb(input int x); if (x > 3) return x; endfunction
  function int comb2(input int x); comb2 = 0; if (x > 3) return x+1; endfunction
  function string str(input int x); return $sformatf("s%0d", x); endfunction
  function rec record(input int x); record.a = 1; return '{x, "q"}; endfunction
  function pair arr(input int x); return '{x, x+1}; endfunction
  function que qu(input int x); return '{x, x+1, x+2}; endfunction
  function real re(input int x); return x / 2.0; endfunction
  function C mk(input int x); return new(x); endfunction
  function int fact(input int n); if (n <= 1) return 1; return n * fact(n-1); endfunction
  function logic [3:0] narrow(input int x); return x; endfunction
  function int kase(input int x); case (x) 1: return 11; 2: return 12; default: return 13; endcase endfunction
  function int prod(input int x);
    prod = 4;
    randsequence(main) main: one { prod += one; }; int one: { return 3; }; endsequence
  endfunction
  function int late(input int x); $strobe("strobe %0d", late); return x; endfunction
  function int out(input int x, output int o, inout int io); o = x+1; io += x; if (x == 3) return 7; o = 50; out = 6; endfunction
  always_comb y = comb(a);
  always_comb z = comb2(a);
  assign q = only(a);
  always @(watched.watched) seen++;
  int o, io; pair pa; que qq; C c; rec rr; string ss; real rl;
  initial begin
    #1 r = f(6); $display("f %0d %0d", r, f.f);
    a = 5; #1 $display("only %0d %0d comb %0d %0d", q, only.only, y, z);
    a = 1; #1 $display("only %0d %0d comb %0d %0d", q, only.only, y, z);
    r = keep(5); r = keep(0); $display("keep %0d", r);
    r = count(); r = count(); r = count(); $display("count %0d", r);
    blank.blank = 9; r = blank(); $display("blank %0d", r);
    r = watched(1); #1 r = watched(1); #1 r = watched(2); #1 $display("seen %0d", seen);
    ss = str(4); $display("%s %s", ss, str.str);
    rr = record(4); $display("%0d %s", record.record.a, record.record.s);
    pa = arr(4); $display("%0d %0d", arr.arr[0], arr.arr[1]);
    qq = qu(4); $display("%0d", qu.qu.size());
    rl = re(5); $display("%g", re.re);
    c = mk(5); $display("%0d", mk.mk.v);
    r = fact(5); $display("%0d %0d", r, fact.fact);
    r = narrow(37); $display("%0d %0d", r, narrow.narrow);
    r = kase(2); $display("%0d %0d", r, kase.kase);
    r = prod(2); $display("%0d %0d", r, prod.prod);
    r = late(8); #1;
    r = out(3, o, io); $display("%0d %0d %0d %0d", r, o, io, out.out);
    r = out(4, o, io); $display("%0d %0d %0d %0d", r, o, io, out.out);
    r = p::pf(3); $display("%0d %0d", r, p::pf.pf);
    r = b0.bf(3); r = b1.bf(1); $display("%0d %0d", b0.bf.bf, b1.bf.bf);
  end
endmodule
