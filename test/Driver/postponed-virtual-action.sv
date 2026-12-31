// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: not %t +TASK 2>&1 | FileCheck %s --check-prefix=TASK --implicit-check-not=BAD
// RUN: not %t +METHOD 2>&1 | FileCheck %s --check-prefix=METHOD --implicit-check-not=BAD
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s
// RUN: not %t +TASK 2>&1 | FileCheck %s --check-prefix=TASK --implicit-check-not=BAD
// RUN: not %t +METHOD 2>&1 | FileCheck %s --check-prefix=METHOD --implicit-check-not=BAD

// A final assertion can dispatch a virtual task. An interface call on
// a derived object can use an inherited implementation (4.4.2.9, 16.4).
// CHECK: pass
// CHECK-NEXT: report 7
// CHECK-NEXT: after 0
// TASK: task 'show' changes object property 'v' of the design during a final assertion
// METHOD: function 'get' changes object property 'v' of the design during $strobe
interface class I;
  pure virtual function int get();
endclass
class A implements I;
  virtual function int get(); return 7; endfunction
  virtual task show(); $display("pass"); endtask
endclass
class B extends A;
  int v;
  virtual function int get(); ++v; $display("BAD"); return v; endfunction
  virtual task show(); ++v; $display("BAD"); endtask
endclass
class D extends B; endclass
module top;
  A a = new;
  D d = new;
  I i;
  task automatic action(); a.show(); endtask
  initial begin
    if ($test$plusargs("TASK")) a = d;
    assert final (1) action();
    #1;
    if ($test$plusargs("METHOD")) i = d; else i = a;
    $strobe("report %0d", i.get());
    #1 $display("after %0d", d.v);
  end
endmodule
