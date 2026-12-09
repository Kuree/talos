// RUN: not talos-opt %s --talos-sim-prepare 2>&1 | FileCheck %s

// A mailbox whose message type is the mailbox itself has no message layout.
// Preparation stops once the type index reports it, so nothing repeats it.

// CHECK: error: cyclic mailbox message specialization
// CHECK: error: mailbox message type is cyclic or unresolved
// CHECK-NOT: error:

!mailbox = !talos.class_handle<@std::@mailbox>
module {
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {}
  talos.sv.symbol.package @std <{hierarchical_name = "std", name = "std", node_id = 2 : i64}> {
    talos.sv.type.class_type @mailbox <{hierarchical_name = "std::mailbox#(mailbox)", name = "mailbox", node_id = 3 : i64, semantic_type = !mailbox,
      is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, has_base_constructor_call = false, has_cycles = false, bitstream_width = 0 : i64,
      declared_interfaces = [], implemented_interfaces = [], generic_parameter_paths = ["std::mailbox#(mailbox)::T"], generic_parameter_symbols = [@std::@mailbox::@T]}> {
      talos.sv.symbol.type_parameter @T <{hierarchical_name = "std::mailbox#(mailbox)::T", name = "T", node_id = 4 : i64, semantic_type = !mailbox}> {}
    }
  }
}
