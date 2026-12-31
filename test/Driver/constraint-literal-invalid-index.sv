// RUN: talos -O0 %s -o %t.o0 && not --status=19 %t.o0 2>/dev/null | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 %s -o %t.o3 && not --status=19 %t.o3 2>/dev/null | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --two-state %s -o %t.two && not --status=19 %t.two 2>/dev/null | FileCheck %s --check-prefix=CHECK --check-prefix=TWO
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && not --status=19 %t.gen 2>/dev/null | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && not --status=19 %t.bc 2>/dev/null | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && not --status=19 %t.chk 2>/dev/null | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR

// 6.3.1, 6.11.2, 7.4.5, 11.5.1, 18.5.12. A literal invalid index in a
// constraint selects no element and is an error, in four-state and in
// --two-state modes. An index of an associative array or of a string and the
// argument of exists() convert to a two-state type first (6.16, 7.8.4), and a
// call index returns a two-state value under --two-state.
class C;
  rand int ra[2];
  rand int t;
  constraint c1 { ra[0] == 3; ra[1] == 5; t == ra[4'b0x01]; }
endclass

class C2;
  rand bit [3:0] rp;
  rand int t;
  constraint c1 { rp == 4'b1111; t == rp[4'b0x01]; }
endclass

module top;
  typedef struct packed { bit [63:0] hi; bit lo; } PS;
  typedef union packed { bit [128:0] a, b; } PU;
  typedef struct { int x; } US;

  int a[2] = '{3, 5};
  bit [3:0] p = 4'b1111;
  bit [64:0] p65 = 65'd3;
  bit [128:0] p129 = 129'd3;
  PS ps_arr[2] = '{'{64'd1, 1'b1}, '{64'd2, 1'b0}};
  PU pu_arr[2] = '{129'd7, 129'd9};
  US us_arr[2] = '{'{3}, '{5}};
  int d[] = '{3, 5};
  int q[$] = '{3, 5};
  int aa[int];
  string s = "AB";
  function automatic logic [3:0] ix();
    return 4'b0x01;
  endfunction
  int t, ok;
  C obj = new;
  C2 obj2 = new;

  initial begin
    aa[0] = 3;
    aa[1] = 5;
    t = 99; ok = std::randomize(t) with { t == a[4'b0x01]; }; $display("a=%0d t=%0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == p[4'b0x01]; }; $display("p=%0d t=%0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == p65[65'hz]; }; $display("p65=%0d t=%0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == p129[129'hz00000000000000000000000000000001]; }; $display("p129=%0d t=%0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == ps_arr[4'b0x01].lo; }; $display("ps=%0d t=%0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == pu_arr[4'b0z01].a[0]; }; $display("pu=%0d t=%0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == us_arr[4'b0x01].x; }; $display("us=%0d t=%0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == d[4'b0x01]; }; $display("d=%0d t=%0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == q[4'b0x01]; }; $display("q=%0d t=%0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == aa[4'b0x01]; }; $display("aa=%0d t=%0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == aa.exists(4'b0x01); }; $display("aae=%0d t=%0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == s[4'b0x01]; }; $display("s=%0d t=%0d", ok, t);
    t = 99; ok = std::randomize(t) with { if (0) t == a[4'b0x01]; t == 7; }; $display("guard=%0d t=%0d", ok, t);
    t = 99; ok = std::randomize(t) with { t == a[ix()]; }; $display("call=%0d t=%0d", ok, t);
    $display("ra=%0d rp=%0d", obj.randomize(), obj2.randomize());
  end
endmodule
// CHECK: a=0 t=99
// CHECK-NEXT: p=0 t=99
// CHECK-NEXT: p65=0 t=99
// CHECK-NEXT: p129=0 t=99
// CHECK-NEXT: ps=0 t=99
// CHECK-NEXT: pu=0 t=99
// CHECK-NEXT: us=0 t=99
// CHECK-NEXT: d=0 t=99
// CHECK-NEXT: q=0 t=99
// CHECK-NEXT: aa=1 t=0
// CHECK-NEXT: aae=1 t=0
// CHECK-NEXT: s=1 t=0
// CHECK-NEXT: guard=1 t=7
// FOUR-NEXT: call=0 t=99
// TWO-NEXT: call=1 t=5
// CHECK-NEXT: ra=0 rp=0
