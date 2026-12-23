// The wait of always @* selects the objects that its statement may read, also
// where the statement does not get to the read: a null handle, an index out of
// range or unknown and a missing key select nothing there, without an error or
// a warning (IEEE 1800-2023 9.4.2.2).
// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe 2>&1 | FileCheck %s --implicit-check-not=null --implicit-check-not=arning --implicit-check-not=rror
interface bus; int f; int q[$]; endinterface
class C; int f; C nx; C o[2]; C q[$]; int d[]; virtual bus v; endclass
class D extends C; int g; endclass
module top;
  bus b(); C h, a[2], q[$], m[string]; D dd; virtual bus vv; logic [1:0] ix; int big = 7;
  int y0, n0, y1, n1, y2, n2, y3, n3, y4, n4, y5, n5, y6, n6, y7, n7, y8, n8, y9, n9;
  always @* begin
    y0 = -1; if (h != null) begin automatic C l = h.nx; if (l != null) y0 = l.f; end
    n0++;
  end
  always @* begin
    y1 = 0; foreach (q[i]) if (q[i] != null && q[i].nx != null) y1 += q[i].nx.f;
    n1++;
  end
  always @* begin
    automatic int i = big; y2 = -1; if (i < 2) begin automatic C l = a[i]; if (l != null) y2 = l.f; end
    n2++;
  end
  always @* begin
    automatic C l; y3 = -1; if (!$isunknown(ix) && ix < q.size()) begin l = q[ix]; if (l != null) y3 = l.f; end
    n3++;
  end
  always @* begin
    y4 = 0; if (h != null) foreach (h.o[i]) if (h.o[i] != null) y4 += h.o[i].f;
    n4++;
  end
  always @* begin
    y5 = 0; if (h != null) foreach (h.q[i]) if (h.q[i] != null && h.q[i].nx != null) foreach (h.q[i].nx.d[j]) y5 += h.q[i].nx.d[j];
    n5++;
  end
  always @* begin
    automatic C l; y6 = -1; if (m.exists("a")) begin l = m["a"]; if (l != null) y6 = l.f; end
    n6++;
  end
  always @* begin
    y7 = -1; if (h != null) begin automatic C l = h; automatic virtual bus w = l.v; y7 = l.d.size(); end
    n7++;
  end
  always @* begin
    y8 = 0; for (int i = -2; i < 5; i++) if (i >= 0 && i < 2 && a[i] != null && a[i].nx != null) y8 += a[i].nx.f;
    n8++;
  end
  always @* begin
    automatic C l; y9 = -1; if (h != null && h.nx != null) begin l = h.nx.nx; if (l != null) y9 = l.f; end
    n9++;
  end
  task s(string w); #1 $display("%s: %0d/%0d %0d/%0d %0d/%0d %0d/%0d %0d/%0d %0d/%0d %0d/%0d %0d/%0d %0d/%0d %0d/%0d", w, y0, n0, y1, n1, y2, n2, y3, n3, y4, n4, y5, n5, y6, n6, y7, n7, y8, n8, y9, n9); endtask
  initial begin automatic C e = new;
    #1 q.push_back(null); s("empty element");
    h = new; s("h");
    h.nx = e; s("h.nx");
    e.f = 3; s("e.f");
    q.push_back(h); s("push");
    e.f = 4; s("e.f");
    ix = 1; s("ix");
    ix = 3; s("ix out");
    h.f = 9; s("h.f");
    big = 1; a[1] = h; s("a[1]");
    big = 100; s("big out");
    h.o[1] = e; s("h.o");
    h.q.push_back(null); s("h.q empty");
    h.q.push_back(h); s("h.q h");
    e.d = '{1, 2}; s("e.d");
    e.d[0] = 5; s("e.d[0]");
    m["a"] = null; s("m empty");
    m["a"] = e; s("m");
    e.f = 5; s("e.f");
    e.nx = h; s("e.nx");
    h.f = 10; s("h.f");
    h = null; s("h empty");
    e.f = 6; s("e.f");
    q.delete(); m.delete(); s("deleted");
    $finish(0);
  end
endmodule

// CHECK: empty element: 0/0 0/1 0/0 -1/1 0/0 0/0 0/0 0/0 0/0 0/0
// CHECK-NEXT: h: -1/1 0/1 0/0 -1/1 0/1 0/1 0/0 0/1 0/0 -1/1
// CHECK-NEXT: h.nx: 0/2 0/1 0/0 -1/1 0/1 0/1 0/0 0/1 0/0 -1/2
// CHECK-NEXT: e.f: 3/3 0/1 0/0 -1/1 0/1 0/1 0/0 0/1 0/0 -1/2
// CHECK-NEXT: push: 3/3 3/2 0/0 -1/2 0/1 0/1 0/0 0/1 0/0 -1/2
// CHECK-NEXT: e.f: 4/4 4/3 0/0 -1/2 0/1 0/1 0/0 0/1 0/0 -1/2
// CHECK-NEXT: ix: 4/4 4/3 0/0 0/3 0/1 0/1 0/0 0/1 0/0 -1/2
// CHECK-NEXT: ix out: 4/4 4/3 0/0 -1/4 0/1 0/1 0/0 0/1 0/0 -1/2
// CHECK-NEXT: h.f: 4/4 4/3 0/0 -1/4 0/1 0/1 0/0 0/1 0/0 -1/2
// CHECK-NEXT: a[1]: 4/4 4/3 9/1 -1/4 0/1 0/1 0/0 0/1 4/1 -1/2
// CHECK-NEXT: big out: 4/4 4/3 -1/2 -1/4 0/1 0/1 0/0 0/1 4/1 -1/2
// CHECK-NEXT: h.o: 4/4 4/3 -1/2 -1/4 4/2 0/1 0/0 0/1 4/1 -1/2
// CHECK-NEXT: h.q empty: 4/4 4/3 -1/2 -1/4 4/2 0/2 0/0 0/1 4/1 -1/2
// CHECK-NEXT: h.q h: 4/4 4/3 -1/2 -1/4 4/2 0/3 0/0 0/1 4/1 -1/2
// CHECK-NEXT: e.d: 4/4 4/3 -1/2 -1/4 4/2 3/4 0/0 0/1 4/1 -1/2
// CHECK-NEXT: e.d[0]: 4/4 4/3 -1/2 -1/4 4/2 7/5 0/0 0/1 4/1 -1/2
// CHECK-NEXT: m empty: 4/4 4/3 -1/2 -1/4 4/2 7/5 -1/1 0/1 4/1 -1/2
// CHECK-NEXT: m: 4/4 4/3 -1/2 -1/4 4/2 7/5 4/2 0/1 4/1 -1/2
// CHECK-NEXT: e.f: 5/5 5/4 -1/2 -1/4 5/3 7/5 5/3 0/1 5/2 -1/2
// CHECK-NEXT: e.nx: 5/5 5/4 -1/2 -1/4 5/3 7/5 5/3 0/1 5/2 9/3
// CHECK-NEXT: h.f: 5/5 5/4 -1/2 -1/4 5/3 7/5 5/3 0/1 5/2 10/4
// CHECK-NEXT: h empty: -1/6 5/4 -1/2 -1/4 0/4 0/6 5/3 -1/2 5/2 -1/5
// CHECK-NEXT: e.f: -1/6 6/5 -1/2 -1/4 0/4 0/6 6/4 -1/2 6/3 -1/5
// CHECK-NEXT: deleted: -1/6 0/6 -1/2 -1/5 0/4 0/6 -1/5 -1/2 6/3 -1/5
