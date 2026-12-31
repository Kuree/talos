// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: not %t +OBJECT 2>&1 | FileCheck %s --check-prefix=OBJECT --implicit-check-not=after
// RUN: not %t +STATIC 2>&1 | FileCheck %s --check-prefix=STATIC --implicit-check-not=after
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s
// RUN: not %t +OBJECT 2>&1 | FileCheck %s --check-prefix=OBJECT --implicit-check-not=after
// RUN: not %t +STATIC 2>&1 | FileCheck %s --check-prefix=STATIC --implicit-check-not=after

// Passing a local queue element by reference retains the handle and its
// dynamic type. A shallow copy has an identity of its own (4.4.2.9, 8.12).
// CHECK: report 41
// CHECK-NEXT: after 40 0
// OBJECT: function 'bump' changes object property 'x' of the design during $strobe
// STATIC: function 'bump' changes 'top.total' during $strobe
module top;
  int total;
  class A;
    int x = 40;
    virtual function int bump(); return ++x; endfunction
  endclass
  class B extends A;
    virtual function int bump(); return ++total; endfunction
  endclass
  A a = new;
  B b = new;
  function automatic int invoke(ref A obj);
    return obj.bump();
  endfunction
  function automatic int report();
    A copy = new a;
    A q[$];
    if ($test$plusargs("OBJECT")) q.push_back(a);
    else if ($test$plusargs("STATIC")) q.push_back(b);
    else q.push_back(copy);
    return invoke(q[0]);
  endfunction
  initial begin
    $strobe("report %0d", report());
    #1 $display("after %0d %0d", a.x, total);
  end
endmodule
