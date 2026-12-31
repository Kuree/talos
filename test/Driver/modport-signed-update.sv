// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O0 -emit-sim %s | FileCheck %s --check-prefix=ACCESS

// One scope comparison supplies both destinations and checks the handle.
// ACCESS-NOT: simulation.virtual_interface.equal
// ACCESS: simulation.virtual_interface.scope
// ACCESS: cf.cond_br {{.*}}({{[^,]+}}, {{[^:]+}} : !simulation.ref<
// ACCESS-NOT: simulation.virtual_interface.scope
// ACCESS: simulation.ref.store

// The signed member maps to two unsigned operands of one instance (10.9, 25.5.4).
typedef struct packed { logic signed [7:0] hi; logic [3:0] lo; } Pair;
interface Bus;
  logic [3:0] a = 0, b = 0, c = 0;
  modport out(output .p(Pair'{ {a, b}, c }));
endinterface
module top;
  Bus i(), j();
  virtual Bus.out v[2];
  int calls;
  function automatic int pick();
    return calls++ % 2;
  endfunction
  task show;
    $display("%h %h %0d", {i.a, i.b, i.c}, {j.a, j.b, j.c}, calls);
  endtask
  initial begin
    v[0] = i;
    v[1] = j;
    #1 v[pick()].p.hi = 8'hab;
    show;
    #1 v[pick()].p.hi <= 8'h56;
    #1 show;
    v[pick()].p.hi++;
    show;
    v[pick()].p.hi += 8'h31;
    show;
    v[pick()].p.hi >>>= 1;
    show;
  end
endmodule

// CHECK: ab0 000 1
// CHECK-NEXT: ab0 560 2
// CHECK-NEXT: ac0 560 3
// CHECK-NEXT: ac0 870 4
// CHECK-NEXT: d60 870 5
