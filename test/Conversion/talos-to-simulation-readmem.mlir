// RUN: talos-opt %s --lower-talos-to-sim='vpi=read' | FileCheck %s

// MLIR-level coverage for the semantic lowering of a descending, bounded
// $readmemh load. Address records and data words take distinct validation
// paths before converging on the token loop. The 512-word declaration still
// emits one token/store loop. An exhausted explicit range has a distinct
// rejection edge so extra data cannot look like a matching EOF. The task runs
// as one event (IEEE 1800-2023 4.7), so a publication batch brackets every
// path from the successful open to the close; the failed open opens none.

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.memory <{hierarchical_name = "top.memory", lifetime = 1 : i32, name = "memory", node_id = 5 : i64, semantic_type = !talos.ranged_unpacked_array<3 : 514 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {
        }
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 7 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
              talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$readmemh", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 9 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                talos.sv.expression.string_literal <{constant_value = "memory.hex", node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<79 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !talos.ranged_unpacked_array<3 : 514 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.memory", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.memory, semantic_type = !talos.ranged_unpacked_array<3 : 514 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.empty_argument <{node_id = 13 : i64, semantic_type = !talos.ranged_unpacked_array<3 : 514 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-DAG: simulation.bytes.constant "WARNING: $readmemh: data word count does not match address range"
// CHECK-DAG: simulation.bytes.constant "ERROR: $readmemh: address is outside the selected memory range"
// CHECK: %[[FD:.*]] = simulation.file.open
// A descriptor of zero means the open failed, so the read is entered only
// once that is ruled out. The address-range check folds into the same branch
// here because this memory's bounds are static.
// CHECK: %[[OPENED:.*]] = arith.cmpi ne, %[[FD]], %{{.*}}
// CHECK: cf.cond_br %[[OPENED]], ^[[READ:bb[0-9]+]], ^[[OPEN_ERROR:bb[0-9]+]]
// CHECK: ^[[LOOP:bb[0-9]+]](%[[CURSOR:.*]]: i64, %[[SAW_ADDRESS:.*]]: i1, %[[COUNT:.*]]: i64, %[[EXHAUSTED:.*]]: i1):
// CHECK-COUNT-1: %[[DATA:.*]], %[[KIND:.*]], %[[ADDRESS:.*]] = simulation.file.readmem_token {{.*}} <{radix = #simulation.radix<hex>}>
// CHECK: cf.cond_br {{.*}}, ^[[COUNT_CHECK:bb[0-9]+]], ^[[CLASSIFY:bb[0-9]+]]
// CHECK: ^[[CLASSIFY]]:
// CHECK: cf.cond_br {{.*}}, ^[[SET_ADDRESS:bb[0-9]+]], ^[[STORE_CHECK:bb[0-9]+]]
// CHECK: ^[[SET_ADDRESS]]:
// CHECK: arith.cmpi sle, %[[ADDRESS]],
// CHECK: cf.cond_br {{.*}}, ^[[LOOP]](%[[ADDRESS]], {{.*}}, %[[COUNT]], {{.*}} : i64, i1, i64, i1), ^[[ADDRESS_ERROR:bb[0-9]+]]
// CHECK: ^[[STORE_CHECK]]:
// CHECK: arith.cmpi sle, %[[CURSOR]],
// CHECK: cf.cond_br {{.*}}, ^[[STORE:bb[0-9]+]], ^[[REJECT:bb[0-9]+]]
// CHECK: ^[[REJECT]]:
// CHECK: cf.cond_br %[[EXHAUSTED]], ^[[EXTRA:bb[0-9]+]], ^[[COUNT_CHECK]]
// CHECK: ^[[EXTRA]]:
// CHECK: cf.cond_br %[[SAW_ADDRESS]], ^[[EXIT:bb[0-9]+]], ^[[WARN:bb[0-9]+]]
// CHECK: ^[[STORE]]:
// CHECK: %[[ELEMENT:.*]] = simulation.packed.unflatten %[[DATA]]
// CHECK: %[[REF:.*]] = simulation.ref.array_element {{.*}}[%[[CURSOR]]]
// CHECK: simulation.ref.store %[[ELEMENT]] to %[[REF]]
// CHECK: cf.br ^[[LOOP]]
// CHECK: ^[[COUNT_CHECK]]:
// CHECK: arith.ori %[[SAW_ADDRESS]],
// CHECK: cf.cond_br {{.*}}, ^[[EXIT]], ^[[WARN]]
// CHECK: ^[[WARN]]:
// CHECK: simulation.display
// CHECK: ^[[ADDRESS_ERROR]]:
// CHECK: simulation.display
// CHECK: ^[[READ]]:
// CHECK-NEXT: simulation.publication.batch_begin
// CHECK-NOT: ^bb
// CHECK: cf.br ^[[LOOP]]({{.*}} : i64, i1, i64, i1)
// The failed-open report names the file and records an unsuccessful run. It
// shares nothing with the read but its exit; in particular it must not close a
// descriptor the open never handed out.
// CHECK: ^[[OPEN_ERROR]]:
// CHECK: simulation.bytes.constant "ERROR: $readmemh: cannot open the memory file
// CHECK: simulation.display
// CHECK-NEXT: simulation.error
// CHECK-NOT: simulation.file.close
// CHECK-NOT: simulation.publication
// CHECK: ^[[EXIT]]:
// CHECK-NEXT: simulation.publication.batch_end
// CHECK-NEXT: simulation.file.close {{.*}}, %[[FD]]
