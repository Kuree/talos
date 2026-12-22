// Erasing an unused method of an interface class closes the gap in the
// ordinals that index the interface's dispatch tables.
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-symbol-dce))' | FileCheck %s --implicit-check-not=@unused

module {
  simulation.design @ordinals {
    simulation.scope.decl 0
    simulation.class.decl @I id 1 <{debug_name = "I", is_abstract = true, is_final = false, is_interface = true}>
    simulation.class.method @unused of @I slot 4294967295 signature_id 11 interface_ordinal 0 : (!simulation.context, !simulation.class_handle<@I>) -> () <{debug_name = "unused", is_final = false, is_pure = true, is_static = false, is_task = false, is_virtual = true}> {sym_visibility = "private"}
    // CHECK: simulation.class.method @first of @I {{.*}}signature_id 12 interface_ordinal 0
    simulation.class.method @first of @I slot 4294967295 signature_id 12 interface_ordinal 1 : (!simulation.context, !simulation.class_handle<@I>) -> () <{debug_name = "first", is_final = false, is_pure = true, is_static = false, is_task = false, is_virtual = true}> {sym_visibility = "private"}
    // CHECK: simulation.class.method @second of @I {{.*}}signature_id 13 interface_ordinal 1
    simulation.class.method @second of @I slot 4294967295 signature_id 13 interface_ordinal 2 : (!simulation.context, !simulation.class_handle<@I>) -> () <{debug_name = "second", is_final = false, is_pure = true, is_static = false, is_task = false, is_virtual = true}> {sym_visibility = "private"}
    simulation.func @__talos_root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32}> attributes {keep = [@first, @second]} {
      simulation.return
    }
  }
}
