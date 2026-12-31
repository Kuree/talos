// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// A part of what a ref argument names can be the target of <=, an output
// argument and a system function, whatever the ref argument is bound to. Only
// the selected bits change (IEEE 1800-2023 10.4.2, 11.5.1, 13.5.2). A <= keeps
// the index of the time when it executes.
// CHECK: queue 10111101
// CHECK-NEXT: class 10111101
// CHECK-NEXT: scan 01010000
// CHECK-NEXT: now 00000000
// CHECK-NEXT: later 10110001
interface bus;
  logic [7:0] y;
endinterface
module top;
  typedef logic [1:0][3:0] words;
  class C;
    words w = 0;
  endclass
  bus b();
  virtual bus vb = b;
  words q[$];
  C c = new;
  int k = 4;
  function automatic void set2(output logic [1:0] v);
    v = 3;
  endfunction
  function automatic void inc(inout logic v);
    v += 1;
  endfunction
  function automatic void fill(ref words t, input int i);
    set2(t[0][3:2]);
    inc(t[0][i]);
    set2(t[1][i-1+:2]);
    inc(t[1][1]);
    set2(t[1][i+3+:2]);
    set2(t[0][i+5+:2]);
  endfunction
  function automatic void scan(ref words t);
    void'($sscanf("5", "%d", t[1]));
  endfunction
  function automatic void put(ref static logic [7:0] r);
    r[k+:2] <= #2 3;
    r[0] <= #1 1;
  endfunction
  initial begin
    q.push_back(0);
    fill(q[0], 0);
    $display("queue %b", q[0]);
    fill(c.w, 0);
    $display("class %b", c.w);
    q[0] = 0;
    scan(q[0]);
    $display("scan %b", q[0]);
    vb.y = 0;
    put(vb.y);
    $display("now %b", vb.y);
    k = 0;
    #1 vb.y[7] = 1;
    #2 $display("later %b", vb.y);
  end
endmodule
