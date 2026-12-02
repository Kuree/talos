// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos \
// RUN:   '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s --check-prefix=CHECK --check-prefix=READ
// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos \
// RUN:   '--lower-talos-to-sim=vpi=off opt-level=0' | FileCheck %s

// An out-of-block method body (IEEE 1800-2023 8.24) is nested under its
// prototype in the semantic IR, but the frontend names its declarations
// through the class. A typedef local to that body resolves to its typespec,
// owned by the method, like one in an in-class body, and types both the
// static and the automatic variable it declares. The typespec inventory is
// built in every VPI mode.
class C;
  extern function int f();
endclass

function int C::f();
  typedef int i_t;
  static i_t s = 4;
  i_t x = 3;
  return x + s;
endfunction

module top;
  initial begin
    static C c = new;
    $display("%0d", c.f());
  end
endmodule

// CHECK: simulation.vpi_object.anchor @[[F:[A-Za-z0-9_]+]] id {{[0-9]+}} type 20 in 0 parent @{{[A-Za-z0-9_]+}} ordinal 0 hierarchy "C::f" debug "f"
// CHECK: simulation.vpi_typespec.decl @[[ALIAS:[A-Za-z0-9_]+]] id {{[0-9]+}} in 0 owner @[[F]] hierarchy "C::f.i_t" debug "i_t"
// CHECK: simulation.storage.decl {{.*}} hierarchy "C::f.s" debug "s" {{.*}}typedefAliases = [@[[ALIAS]]]
// READ: simulation.vpi_local.decl {{.*}} hierarchy "C::f.x" debug "x" : i32 <{{.*}}typedefAliases = [@[[ALIAS]]]
