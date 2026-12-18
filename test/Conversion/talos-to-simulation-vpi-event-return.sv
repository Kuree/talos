// RUN: talos --vpi=full -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 37.41 gives a function's vpiReturn a variable, and a named
// event (37.27) is not one, so a function returning an event has no vpiReturn
// relation; one returning an int keeps it. The event relation used to be
// emitted and refused as "not a legal non-containment traversal in the
// generated VPI model", for a class method and a module function alike.

// CHECK: simulation.vpi_local.decl {{.*}} hierarchy "C::get.get" {{.*}} : !simulation.event
// CHECK-NOT: selector 666
// CHECK: simulation.vpi_local.decl @[[COUNT:[^ ]+]] {{.*}} hierarchy "C::count.count" {{.*}} : i32
// CHECK: simulation.vpi_relation.decl {{.*}} selector 666 handle ordinal 0 to <kind = symbol, symbol = @[[COUNT]]>
// CHECK: simulation.vpi_local.decl {{.*}} hierarchy "top.pick.pick" {{.*}} : !simulation.event
// CHECK-NOT: selector 666
// CHECK: simulation.vpi_local.decl @[[TALLY:[^ ]+]] {{.*}} hierarchy "top.tally.tally" {{.*}} : i32
// CHECK: simulation.vpi_relation.decl {{.*}} selector 666 handle ordinal 0 to <kind = symbol, symbol = @[[TALLY]]>

class C;
  event ev;
  int n;
  function event get(); return ev; endfunction
  function int count(); return n; endfunction
endclass

module top;
  event ev;
  function automatic event pick(); return ev; endfunction
  function automatic int tally(); return 1; endfunction
  initial begin
    C c = new;
    $display("%0d %0d %0d %0d", c.get() == c.ev, c.count(), pick() == ev,
             tally());
  end
endmodule
