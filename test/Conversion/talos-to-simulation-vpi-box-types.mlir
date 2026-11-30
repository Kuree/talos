// RUN: talos-opt %s '--lower-talos-to-sim=vpi=full opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=vpi=off opt-level=0' | FileCheck %s --check-prefix=OFF
!word = !talos.integral<32, true, false, 31 : 0, int>
!mailbox = !talos.class_handle<@std::@mailbox>
module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.type_alias @word <{
        hierarchical_name = "$unit::Word", name = "Word", node_id = 3 : i64, semantic_type = !word
      }> attributes {vpi_typedef_layers = [{aliases = [@root::@unit::@word], path = array<i64>}]} {}
    }
    talos.sv.symbol.instance @instance <{hierarchical_name = "top", name = "top", node_id = 4 : i64, is_uninstantiated = false, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> {
        talos.sv.symbol.variable @box <{hierarchical_name = "top.box", name = "box", node_id = 6 : i64, lifetime = 1 : i32, semantic_type = !mailbox}> {}
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_unit_fs = 1000000 : i64, time_precision_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "put", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 9 : i64, referenced_path = "std::mailbox#(dynamic_singular_type)::put", referenced_symbol = @std::@mailbox::@put, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.box", referenced_symbol = @root::@instance::@body::@box, semantic_type = !mailbox}> attributes {is_signed = false} {}
              talos.sv.expression.integer_literal <{
                constant_value = "-3", is_declared_unsized = true, node_id = 11 : i64, semantic_type = !word
              }> attributes {
                is_signed = true,
                vpi_typedef_layers = [{aliases = [@root::@unit::@word], path = array<i64>}]
              } {}
            }
          }
        }
      }
    }
  }
  talos.sv.symbol.package @std <{hierarchical_name = "std", name = "std", node_id = 12 : i64}> {
    talos.sv.type.class_type @mailbox <{hierarchical_name = "std::mailbox#(dynamic_singular_type)", name = "mailbox", node_id = 13 : i64, semantic_type = !mailbox,
      is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, has_base_constructor_call = false, has_cycles = false, bitstream_width = 0 : i64,
      declared_interfaces = [], implemented_interfaces = [], generic_parameter_paths = ["std::mailbox#(dynamic_singular_type)::T"], generic_parameter_symbols = [@std::@mailbox::@T]}> {
      talos.sv.symbol.type_parameter @T <{hierarchical_name = "std::mailbox#(dynamic_singular_type)::T", name = "T", node_id = 14 : i64, semantic_type = !talos.untyped}> {}
      talos.sv.symbol.subroutine @put <{
        hierarchical_name = "std::mailbox#(dynamic_singular_type)::put", is_builtin, name = "put", node_id = 15 : i64,
        semantic_type = !talos.subroutine<(!talos.untyped) -> (), true>, subroutine_kind = 1 : i32
      }> attributes {time_unit_fs = 1000000 : i64, time_precision_fs = 1000000 : i64} {
        talos.sv.statement.list <{node_id = 16 : i64}> {}
        talos.sv.symbol.formal_argument @message <{direction = 0 : i32, hierarchical_name = "std::mailbox#(dynamic_singular_type)::put.message", name = "message", node_id = 17 : i64, semantic_type = !talos.untyped}> {}
      }
    }
  }
}
// CHECK: simulation.vpi_box_type.decl @[[BOX:__talos_vpi_box_type_[0-9]+]] id 1 : i32
// CHECK-SAME: typedefAliases = [@{{.*}}]
// CHECK: simulation.box.bind_type %{{.*}} to @[[BOX]] : !simulation.dynamic_array<i32>
// OFF-NOT: simulation.vpi_box_type.decl
// OFF-NOT: simulation.box.bind_type
// OFF: simulation.box.pack
