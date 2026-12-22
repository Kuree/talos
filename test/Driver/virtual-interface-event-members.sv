// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A named event of an interface is waited for, triggered, tested and assigned
// through a virtual interface, also one of a generate block or of a nested
// instance, and only the event of the selected instance is meant (IEEE
// 1800-2023 15.5, 25.9).
interface leaf;
  event e;
  int n;
  always @(e) n++;
endinterface
interface ifc;
  event e;
  int n;
  leaf l0(), l1();
  always @(e) n++;
  for (genvar i = 0; i < 2; i++) begin : g
    event e;
    int n;
    always @(e) n++;
  end
endinterface
module top;
  ifc i0(), i1();
  virtual ifc v = i0;
  int a, b, c, d;
  class K;
    virtual ifc v;
    task pulse(); ->v.e; endtask
    task waits(); @(v.e); endtask
    function bit seen(); return v.e.triggered; endfunction
  endclass
  K k = new;
  always @(v.e) a++;
  always @(v.g[1].e) b++;
  always @(v.l1.e) c++;
  initial begin
    k.v = i1;
    #1 ->v.e;
    // The processes that wait already keep the event of the instance that
    // the handle selected when they began to wait.
    #1 v = i1;
    ->i0.e;
    ->i0.g[1].e;
    ->i0.l1.e;
    #1;
    // CHECK: 2 2 0, 1 1
    $display("%0d %0d %0d, %0d %0d", a, i0.n, i1.n, b, c);
    a = 0;
    b = 0;
    c = 0;
    k.pulse();
    // CHECK-NEXT: seen 1
    $display("seen %0d", k.seen());
    #1;
    // CHECK-NEXT: 1 2 1 seen 0
    $display("%0d %0d %0d seen %0d", a, i0.n, i1.n, k.seen());
    fork
      begin
        k.waits();
        d++;
      end
    join_none
    #1 ->>v.e;
    // CHECK-NEXT: 1 0
    $display("%0d %0d", a, d);
    #1;
    // CHECK-NEXT: 2 1
    $display("%0d %0d", a, d);
    ->>#3 v.e;
    #2;
    // CHECK-NEXT: 2
    $display("%0d", a);
    #2;
    // CHECK-NEXT: 3
    $display("%0d", a);
    fork
      begin
        wait (v.e.triggered);
        d++;
      end
    join_none
    #1 ->i1.e;
    ->v.g[0].e;
    ->v.g[1].e;
    ->v.l1.e;
    #1;
    // CHECK-NEXT: 2, 1 1 1 1, 1 1 0 1
    $display("%0d, %0d %0d %0d %0d, %0d %0d %0d %0d", d, b, i1.g[0].n,
             i1.g[1].n, i0.g[1].n, c, i1.l1.n, i1.l0.n, i0.l1.n);
    // CHECK-NEXT: 0 1
    $display("%0d %0d", v.e == i0.e, v.e == i1.e);
    v.e = i0.e;
    // CHECK-NEXT: 1
    $display("%0d", v.e == i0.e);
    $finish(0);
  end
endmodule
