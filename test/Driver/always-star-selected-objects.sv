// always @* waits before its statement, whose own variables don't exist then, so
// IEEE 1800-2023 9.4.2.2 gives no exact list of what is read through them. The
// wait watches each object that the statement can select: that of every value it
// assigns to a handle, and each element of an array that a loop variable goes
// through, also before the first run. Each entry is the value and the number of
// runs of one process.
// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s
`timescale 1ns/100ps
class C; int f; C nx; int d[]; int q[$]; function new(int v = 0); f = v; endfunction endclass
typedef int Q[$];
module top;
  C a, b, o[4], s[3:1], oq[$], od[], two[2][2]; Q q; int k; bit sel;
  int y0, n0, y1, n1, y2, n2, y3, n3, y4, n4, y5, n5, y6, n6;
  int y7, n7, y8, n8, y9, n9, y10, n10, y11, n11, y12, n12, y13, n13;
  always @* begin
    y0 = 0; foreach (oq[i]) y0 += oq[i].f;
    n0++;
  end
  always @* begin
    y1 = 0; for (int i = 0; i < 4; i++) if (o[i] != null) y1 += o[i].f;
    n1++;
  end
  always @* begin
    y2 = 0; for (int i = 0; i < 4; i++) begin automatic C l = o[i]; if (l != null) y2 += l.f; end
    n2++;
  end
  always @* begin
    automatic C l = a; y3 = l != null ? l.f : -1;
    n3++;
  end
  always @* begin
    automatic C l; l = sel ? a : b; y4 = l != null ? l.f : -1;
    n4++;
  end
  always @* begin
    automatic C l; if (sel) l = a; else l = b; y5 = l != null ? l.d.size() : -1;
    n5++;
  end
  always @* begin
    y6 = 0; foreach (s[i]) if (s[i] != null) y6 = y6 * 10 + s[i].f;
    n6++;
  end
  always @* begin
    y7 = 0; foreach (two[i, j]) if (two[i][j] != null) y7 = y7 * 10 + two[i][j].f;
    n7++;
  end
  always @* begin
    y8 = 0; foreach (oq[i]) foreach (oq[i].q[j]) y8 += oq[i].q[j];
    n8++;
  end
  always @* begin
    automatic Q l[$]; l.push_back(q); l[0].push_back(1); y9 = l[0].size();
    n9++;
  end
  always @* begin
    y10 = 0; foreach (od[i]) if (od[i].nx != null) y10 += od[i].nx.f;
    n10++;
  end
  always @* begin
    automatic int i = sel; y11 = o[i] != null ? o[i].f : -1;
    n11++;
  end
  always @* begin
    automatic C l = a; automatic C m = l; y12 = m != null ? m.f : -1;
    n12++;
  end
  always @* begin
    automatic C l = o[k]; y13 = l != null ? l.f : -1;
    n13++;
  end
  task show(string what);
    #1 $write("%s:", what);
    $write(" %0d/%0d", y0, n0); $write(" %0d/%0d", y1, n1); $write(" %0d/%0d", y2, n2); $write(" %0d/%0d", y3, n3);
    $write(" %0d/%0d", y4, n4); $write(" %0d/%0d", y5, n5); $write(" %0d/%0d", y6, n6); $write(" %0d/%0d", y7, n7);
    $write(" %0d/%0d", y8, n8); $write(" %0d/%0d", y9, n9); $write(" %0d/%0d", y10, n10); $write(" %0d/%0d", y11, n11);
    $write(" %0d/%0d", y12, n12); $write(" %0d/%0d", y13, n13);
    $display;
  endtask
  initial begin
    #1 a = new(1); b = new(2); foreach (o[i]) o[i] = new(i); foreach (s[i]) s[i] = new(i);
    foreach (two[i, j]) two[i][j] = new(i * 2 + j); oq.push_back(a); oq.push_back(b); od = new[2]; foreach (od[i]) od[i] = new; q = '{5};
    show("set");
    a.f = 11; show("a.f");
    b.f = 12; show("b.f");
    o[2].f = 20; show("o[2].f");
    s[2].f = 9; show("s[2].f");
    two[1][0].f = 7; show("two.f");
    a.d = new[3]; show("a.d");
    b.d = new[4]; show("b.d");
    a.q.push_back(6); show("a.q");
    b.q = '{1, 2}; show("b.q");
    b.q[1] = 5; show("b.q[1]");
    od[1].nx = a; show("nx");
    a.f = 13; show("a.f");
    sel = 1; show("sel");
    o[1].f = 31; show("o[1].f");
    q.push_back(3); show("q");
    void'(oq.pop_front()); show("pop");
    a = b; show("a=b");
    b.f = 50; show("b.f");
    o[3] = null; show("null");
    k = 1; show("k");
    o[2].f = 5; show("o[2].f");
    o[1].f = 6; show("o[1].f");
    $finish(0);
  end
endmodule

// The objects exist before the processes first wait.
module early;
  C a = new(1), o[2] = '{C::new(3), C::new(4)};
  C oq[$] = '{a};
  int y0 = -9, y1 = -9, y2 = -9;
  always @* begin
    automatic C l = a; y0 = l.f;
  end
  always @* begin
    y1 = 0; for (int i = 0; i < 2; i++) y1 += o[i].f;
  end
  always @* begin
    y2 = 0; foreach (oq[i]) y2 += oq[i].f;
  end
  initial begin
    #0.1 a.f = 7;
    #0.1 $display("early: %0d %0d %0d", y0, y1, y2);
    o[1].f = 10; #0.1 $display("early: %0d %0d %0d", y0, y1, y2);
  end
endmodule

// CHECK: early: 7 -9 7
// CHECK-NEXT: early: 7 13 7
// CHECK-NEXT: set: 3/1 6/1 6/1 1/1 2/1 0/1 321/1 123/1 0/1 2/1 0/1 0/1 1/1 0/1
// CHECK-NEXT: a.f: 13/2 6/1 6/1 11/2 2/2 0/1 321/1 123/1 0/1 2/1 0/1 0/1 11/2 0/1
// CHECK-NEXT: b.f: 23/3 6/1 6/1 11/2 12/3 0/1 321/1 123/1 0/1 2/1 0/1 0/1 11/2 0/1
// CHECK-NEXT: o[2].f: 23/3 24/2 24/2 11/2 12/3 0/1 321/1 123/1 0/1 2/1 0/1 0/1 11/2 0/1
// CHECK-NEXT: s[2].f: 23/3 24/2 24/2 11/2 12/3 0/1 391/2 123/1 0/1 2/1 0/1 0/1 11/2 0/1
// CHECK-NEXT: two.f: 23/3 24/2 24/2 11/2 12/3 0/1 391/2 173/2 0/1 2/1 0/1 0/1 11/2 0/1
// CHECK-NEXT: a.d: 23/3 24/2 24/2 11/2 12/3 0/2 391/2 173/2 0/1 2/1 0/1 0/1 11/2 0/1
// CHECK-NEXT: b.d: 23/3 24/2 24/2 11/2 12/3 4/3 391/2 173/2 0/1 2/1 0/1 0/1 11/2 0/1
// CHECK-NEXT: a.q: 23/3 24/2 24/2 11/2 12/3 4/3 391/2 173/2 6/2 2/1 0/1 0/1 11/2 0/1
// CHECK-NEXT: b.q: 23/3 24/2 24/2 11/2 12/3 4/3 391/2 173/2 9/3 2/1 0/1 0/1 11/2 0/1
// CHECK-NEXT: b.q[1]: 23/3 24/2 24/2 11/2 12/3 4/3 391/2 173/2 12/4 2/1 0/1 0/1 11/2 0/1
// CHECK-NEXT: nx: 23/3 24/2 24/2 11/2 12/3 4/3 391/2 173/2 12/4 2/1 11/2 0/1 11/2 0/1
// CHECK-NEXT: a.f: 25/4 24/2 24/2 13/3 12/4 4/3 391/2 173/2 12/4 2/1 13/3 0/1 13/3 0/1
// CHECK-NEXT: sel: 25/4 24/2 24/2 13/3 13/5 3/4 391/2 173/2 12/4 2/1 13/3 1/2 13/3 0/1
// CHECK-NEXT: o[1].f: 25/4 54/3 54/3 13/3 13/5 3/4 391/2 173/2 12/4 2/1 13/3 31/3 13/3 0/1
// CHECK-NEXT: q: 25/4 54/3 54/3 13/3 13/5 3/4 391/2 173/2 12/4 3/2 13/3 31/3 13/3 0/1
// CHECK-NEXT: pop: 12/5 54/3 54/3 13/3 13/5 3/4 391/2 173/2 6/5 3/2 13/3 31/3 13/3 0/1
// CHECK-NEXT: a=b: 12/5 54/3 54/3 12/4 12/6 4/5 391/2 173/2 6/5 3/2 13/3 31/3 12/4 0/1
// CHECK-NEXT: b.f: 50/6 54/3 54/3 50/5 50/7 4/5 391/2 173/2 6/5 3/2 13/3 31/3 50/5 0/1
// CHECK-NEXT: null: 50/6 51/4 51/4 50/5 50/7 4/5 391/2 173/2 6/5 3/2 13/3 31/4 50/5 0/2
// CHECK-NEXT: k: 50/6 51/4 51/4 50/5 50/7 4/5 391/2 173/2 6/5 3/2 13/3 31/4 50/5 31/3
// CHECK-NEXT: o[2].f: 50/6 36/5 36/5 50/5 50/7 4/5 391/2 173/2 6/5 3/2 13/3 31/4 50/5 31/3
// CHECK-NEXT: o[1].f: 50/6 11/6 11/6 50/5 50/7 4/5 391/2 173/2 6/5 3/2 13/3 6/5 50/5 6/4
