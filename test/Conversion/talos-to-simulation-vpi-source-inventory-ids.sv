// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos \
// RUN:   '--lower-talos-to-sim=vpi=full opt-level=0' \
// RUN:   | FileCheck %s --check-prefix=CHECK --check-prefix=FULL
// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos \
// RUN:   '--lower-talos-to-sim=vpi=off opt-level=0' | FileCheck %s

// Class members share the VPI source inventory ID space with object anchors.
// The property spec and attribute anchors created after topology take the
// next free IDs instead of reusing a class member's. The inventory is also
// built under --vpi=off, where native builds prune it after unit lowering.
module top;
  class C;
    int p;
  endclass
  logic clk = 0;
  (* va = 2 *) logic a = 1;
  check: assert property (@(posedge clk) a);
endmodule

// CHECK: simulation.vpi_class_member.decl {{[^ ]+}} id [[#MEMBER:]] in
// CHECK: simulation.vpi_class_member.decl {{[^ ]+}} id [[#MEMBER+1]] in
// CHECK: simulation.vpi_object.anchor {{[^ ]+}} id [[#MEMBER+2]] type 656
// FULL: simulation.vpi_object.anchor {{[^ ]+}} id [[#MEMBER+3]] type 105 {{.*}} debug "va"
