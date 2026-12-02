// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos \
// RUN:   '--test-talos-set-module-attributes=attrs="{llvm.data_layout = \"e-m:e-p:64:64-i64:64-n8:16:32:64-S128\"}"' \
// RUN:   '--lower-talos-to-sim=opt-level=0 vpi=read' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=read' | FileCheck %s

// vpiInstance returns "the immediate instance (package, module, interface, or
// program) in which the object is instantiated" (IEEE 1800-2023 37.10,
// detail 3), and only an instance iterates typespecs through vpiTypespec (the
// 37.25 diagram, as the generated traversal model encodes it). The typespec of
// a virtual interface (37.29) declared in a class, a subroutine formal, a
// statement block or a generate block therefore belongs to the enclosing
// package, compilation unit or module, never to the interface instance it
// refers to. The bytecode encoder accepts only legal relations.
interface pkg_if;
  logic [7:0] data;
endinterface

interface unit_if;
  logic [7:0] data;
endinterface

interface mod_if;
  logic [7:0] data;
  modport mon(input data);
endinterface

interface blk_if;
  logic [7:0] data;
endinterface

interface task_if;
  logic [7:0] data;
endinterface

interface gen_if;
  logic [7:0] data;
endinterface

package tpkg;
  class drv;
    virtual pkg_if vif;
  endclass
endpackage

class unit_drv;
  virtual unit_if vif;
endclass

module top;
  import tpkg::*;
  // The block names blk_if before any class does.
  initial begin : b
    virtual blk_if x;
    x = null;
  end
  class mon;
    virtual mod_if.mon vif;
  endclass
  task automatic t(virtual task_if v);
  endtask
  if (1) begin : g
    virtual gen_if gv;
  end
  pkg_if pif();
  unit_if uif();
  // A virtual interface refers to this instance, which carries the identity.
  mod_if mif();
  initial begin
    static drv d = new;
    static unit_drv u = new;
    static mon m = new;
    d.vif = pif;
    u.vif = uif;
    m.vif = mif;
  end
endmodule

// CHECK: simulation.vpi_object.anchor @[[UNIT:[A-Za-z0-9_]+]] id {{[0-9]+}} type 600 {{.*}}hierarchy "$unit" debug
// CHECK: simulation.vpi_object.anchor @[[PKG:[A-Za-z0-9_]+]] id {{[0-9]+}} type 600 {{.*}}hierarchy "tpkg" debug "tpkg"
// CHECK: simulation.vpi_object.anchor @[[TOP:[A-Za-z0-9_]+]] id {{[0-9]+}} type 32 {{.*}}hierarchy "top" debug "top"
// CHECK-DAG: simulation.vpi_typespec.decl @{{[A-Za-z0-9_]+}}_modport_ id {{[0-9]+}} in {{[0-9]+}} owner @[[PKG]] hierarchy "{{[^"]*}}" debug "pkg_if"
// CHECK-DAG: simulation.vpi_typespec.decl @{{[A-Za-z0-9_]+}}_modport_ id {{[0-9]+}} in {{[0-9]+}} owner @[[UNIT]] hierarchy "{{[^"]*}}" debug "unit_if"
// CHECK-DAG: simulation.vpi_typespec.decl @{{[A-Za-z0-9_]+}}_modport_ id {{[0-9]+}} in {{[0-9]+}} owner @[[TOP]] hierarchy "{{[^"]*}}" debug "mod_if"
// CHECK-DAG: simulation.vpi_typespec.decl @{{[A-Za-z0-9_]+}}_modport_6D6F6E id {{[0-9]+}} in {{[0-9]+}} owner @[[TOP]] hierarchy "{{[^"]*}}" debug "mod_if"
// CHECK-DAG: simulation.vpi_typespec.decl @{{[A-Za-z0-9_]+}}_modport_ id {{[0-9]+}} in {{[0-9]+}} owner @[[TOP]] hierarchy "{{[^"]*}}" debug "blk_if"
// CHECK-DAG: simulation.vpi_typespec.decl @{{[A-Za-z0-9_]+}}_modport_ id {{[0-9]+}} in {{[0-9]+}} owner @[[TOP]] hierarchy "{{[^"]*}}" debug "task_if"
// CHECK-DAG: simulation.vpi_typespec.decl @{{[A-Za-z0-9_]+}}_modport_ id {{[0-9]+}} in {{[0-9]+}} owner @[[TOP]] hierarchy "{{[^"]*}}" debug "gen_if"
