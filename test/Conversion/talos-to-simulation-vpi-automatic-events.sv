// RUN: talos --vpi=read -emit-sim %s -o %t.mlir
// RUN: FileCheck %s --check-prefix=ANCHOR --input-file=%t.mlir
// RUN: FileCheck %s --check-prefix=LOCAL --input-file=%t.mlir

// IEEE 1800-2023 37.43: an automatic event or event array belongs to the
// frames of its task, function or block, which list it as a frame local. It
// also had a static anchor, parented to the module for a named block, and the
// two declarations failed design database validation under --vpi=read. A
// static event of a task keeps its anchor.

// ANCHOR-NOT: simulation.vpi_object.anchor {{.*}} hierarchy "top.{{pick|work|named}}.
// ANCHOR: simulation.vpi_object.anchor {{.*}} type 34 {{.*}} hierarchy "top.keep.kept"
// ANCHOR-NOT: simulation.vpi_object.anchor {{.*}} hierarchy "top.{{pick|work|named}}.

// LOCAL-DAG: simulation.vpi_local.decl {{.*}} hierarchy "top.pick.pick" {{.*}} : !simulation.event
// LOCAL-DAG: simulation.vpi_local.decl {{.*}} hierarchy "top.pick.e" {{.*}} : !simulation.event
// LOCAL-DAG: simulation.vpi_local.decl {{.*}} hierarchy "top.work.local_ev" {{.*}} : !simulation.event
// LOCAL-DAG: simulation.vpi_local.decl {{.*}} hierarchy "top.work.many" {{.*}} : !simulation.unpacked_array<0 : 1 x !simulation.event>
// LOCAL-DAG: simulation.vpi_local.decl {{.*}} hierarchy "top.named.e" {{.*}} : !simulation.event

module top;
  function automatic event pick(); event e; return e; endfunction
  task automatic work(); event local_ev; event many[2]; ->local_ev; endtask
  task keep(); event kept; ->kept; endtask
  initial begin : named
    automatic event e;
    ->e;
    work();
    keep();
    $display("%0d", pick() == e);
  end
endmodule
