// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' \
// RUN:   | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' \
// RUN:   '--encode-talos-sim-to-bytecode=require-bytecode' \
// RUN:   | FileCheck %s --check-prefix=BYTECODE
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' \
// RUN:   --encode-talos-sim-to-bytecode \
// RUN:   | FileCheck %s --check-prefix=AUTO
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' \
// RUN:   '--encode-talos-sim-to-bytecode=require-bytecode' \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines \
// RUN:   | FileCheck %s --check-prefix=HYBRID

!bits = !talos.ranged_packed_array<7 : 0 x
    !talos.integral<1, false, true, 0 : 0, logic>>
!nibbles = !talos.dynarray<!talos.integral<4, false, true, 3 : 0, logic>>
!class = !talos.class_handle<@root::@unit::@C>

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  simulation.class_bitstream_source
} {
  talos.sv.symbol.definition @top_def <{
    definition_kind = 0 : i32, hierarchical_name = "top", name = "top",
    node_id = 1 : i64
  }> {}
  talos.sv.symbol.root @root <{
    hierarchical_name = "$root", name = "$root", node_id = 2 : i64
  }> {
    talos.sv.symbol.compilation_unit @unit <{
      hierarchical_name = "$unit", node_id = 3 : i64
    }> {
      talos.sv.type.class_type @C <{
        bitstream_width = 8 : i64, declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false,
        hierarchical_name = "C", implemented_interfaces = [],
        is_abstract = false, is_final = false, is_interface = false,
        is_uninstantiated = false, name = "C", node_id = 4 : i64,
        semantic_type = !class,
        this_variable_path = "C::this",
        this_variable_symbol = @root::@unit::@C::@class_this
      }> {
        talos.sv.symbol.class_property @value <{
          hierarchical_name = "C::value", member_visibility = 0 : i32,
          name = "value", node_id = 5 : i64,
          semantic_type = !talos.integral<8, false, false, 7 : 0, byte>
        }> {}
        talos.sv.symbol.subroutine @direct <{
          hierarchical_name = "C::direct", name = "direct", node_id = 6 : i64,
          return_variable_path = "C::direct.direct",
          return_variable_symbol = @root::@unit::@C::@direct::@direct_result,
          semantic_type = !talos.subroutine<() -> !bits, false>,
          subroutine_kind = 0 : i32,
          this_variable_path = "C::direct.this",
          this_variable_symbol = @root::@unit::@C::@direct::@direct_this
        }> attributes {
          time_precision_fs = 1 : i64, time_unit_fs = 1 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 123 : i64
          }> {
            talos.sv.expression.assignment <{
              assignment_kind = 0 : i32,
              node_id = 124 : i64, semantic_type = !bits
            }> attributes {
              is_signed = false
            } {
              talos.sv.expression.named_value <{
                node_id = 125 : i64,
                referenced_path = "C::direct.streamed",
                referenced_symbol = @root::@unit::@C::@direct::@streamed,
                semantic_type = !bits
              }> attributes {
                is_signed = false
              } {}
              talos.sv.expression.streaming <{
                bitstream_width = 8 : i64, is_fixed_size = true, node_id = 121 : i64,
                semantic_type = !talos.void, slice_size = 0 : i64,
                stream_count = 1 : i64, stream_with_flags = array<i64: 0>
              }> attributes {
                is_signed = false
              } {
                talos.sv.expression.named_value <{
                  node_id = 122 : i64,
                  referenced_path = "C::direct.this",
                  referenced_symbol = @root::@unit::@C::@direct::@direct_this,
                  semantic_type = !class
                }> attributes {
                  is_signed = false
                } {}
              }
            }
          }
          talos.sv.statement.return <{node_id = 7 : i64}> {
            talos.sv.expression.conversion <{
              node_id = 8 : i64,
              semantic_type = !bits
            }> attributes {
              is_implicit = false, is_signed = false
            } {
              talos.sv.expression.named_value <{
                node_id = 9 : i64,
                referenced_path = "C::direct.this",
                referenced_symbol = @root::@unit::@C::@direct::@direct_this,
                semantic_type = !class
              }> attributes {
                is_signed = false
              } {}
            }
          }
          talos.sv.symbol.variable @streamed <{
            hierarchical_name = "C::direct.streamed", lifetime = 0 : i32,
            name = "streamed", node_id = 120 : i64, semantic_type = !bits
          }> {}
          talos.sv.symbol.variable @direct_result <{
            hierarchical_name = "C::direct.direct", is_compiler_generated,
            name = "direct", node_id = 10 : i64, semantic_type = !bits
          }> {}
          talos.sv.symbol.variable @direct_this <{
            hierarchical_name = "C::direct.this", is_compiler_generated,
            is_const, name = "this", node_id = 11 : i64,
            semantic_type = !class
          }> {}
        }
        talos.sv.symbol.subroutine @indirect <{
          hierarchical_name = "C::indirect", name = "indirect",
          node_id = 12 : i64,
          return_variable_path = "C::indirect.indirect",
          return_variable_symbol = @root::@unit::@C::@indirect::@indirect_result,
          semantic_type = !talos.subroutine<(!class) -> !bits, false>,
          subroutine_kind = 0 : i32,
          this_variable_path = "C::indirect.this",
          this_variable_symbol = @root::@unit::@C::@indirect::@indirect_this
        }> attributes {
          time_precision_fs = 1 : i64, time_unit_fs = 1 : i64
        } {
          talos.sv.statement.return <{node_id = 13 : i64}> {
            talos.sv.expression.conversion <{
              node_id = 14 : i64,
              semantic_type = !bits
            }> attributes {
              is_implicit = false, is_signed = false
            } {
              talos.sv.expression.named_value <{
                node_id = 15 : i64,
                referenced_path = "C::indirect.other",
                referenced_symbol = @root::@unit::@C::@indirect::@other,
                semantic_type = !class
              }> attributes {
                is_signed = false
              } {}
            }
          }
          talos.sv.symbol.variable @indirect_result <{
            hierarchical_name = "C::indirect.indirect", is_compiler_generated,
            name = "indirect", node_id = 16 : i64, semantic_type = !bits
          }> {}
          talos.sv.symbol.formal_argument @other <{
            direction = 0 : i32, hierarchical_name = "C::indirect.other",
            name = "other", node_id = 17 : i64, semantic_type = !class
          }> {}
          talos.sv.symbol.variable @indirect_this <{
            hierarchical_name = "C::indirect.this", is_compiler_generated,
            is_const, name = "this", node_id = 18 : i64,
            semantic_type = !class
          }> {}
        }
        talos.sv.symbol.variable @class_this <{
          hierarchical_name = "C::this", is_compiler_generated, is_const,
          name = "this", node_id = 19 : i64, semantic_type = !class
        }> {}
      }
    }
    talos.sv.symbol.instance @top <{
      hierarchical_name = "top", is_uninstantiated = false, name = "top",
      node_id = 20 : i64, referenced_path = "top",
      referenced_symbol = @top_def
    }> {
      talos.sv.symbol.instance_body @top_body <{
        hierarchical_name = "top", name = "top", node_id = 21 : i64
      }> attributes {
        time_precision_fs = 1 : i64,
        time_unit_fs = 1 : i64
      } {
        talos.sv.symbol.variable @object <{
          hierarchical_name = "top.object", lifetime = 1 : i32,
          name = "object", node_id = 129 : i64, semantic_type = !class
        }> {}
        talos.sv.symbol.variable @nibbles <{
          hierarchical_name = "top.nibbles", lifetime = 1 : i32,
          name = "nibbles", node_id = 130 : i64, semantic_type = !nibbles
        }> {
          talos.sv.expression.conversion <{
            node_id = 131 : i64,
            semantic_type = !nibbles
          }> attributes {
            is_implicit = false, is_signed = false
          } {
            talos.sv.expression.named_value <{
              node_id = 132 : i64,
              referenced_path = "top.object",
              referenced_symbol = @root::@top::@top_body::@object,
              semantic_type = !class
            }> attributes {
              is_signed = false
            } {}
          }
        }
      }
    }
  }
}

// CHECK: simulation.class.field
// CHECK-SAME: simulation.class_bitstream_member
// CHECK-SAME: simulation.class_bitstream_visibility = #simulation.member_visibility<public>
// CHECK-LABEL: simulation.func private @{{.*direct}}
// CHECK-COUNT-2: simulation.recursive.export_bitstream
// CHECK-SAME: class_allow_hidden_root
// CHECK-LABEL: simulation.func private @{{.*indirect}}
// CHECK: simulation.recursive.export_bitstream
// CHECK-NOT: class_allow_hidden_root
// CHECK-LABEL: simulation.func private @{{[^ (]+}}
// CHECK-SAME: simulation.hierarchical_name = "top.nibbles"
// CHECK: simulation.recursive.export_bitstream
// CHECK-SAME: -> (!simulation.logic<8>, i1, !simulation.managed_watch)
// CHECK: arith.constant {{.*}} 2 : i64
// CHECK: simulation.container.create
// CHECK-SAME: -> !simulation.dynamic_array<!simulation.logic<4>>

// BYTECODE: runtime.class_bitstream_blob = array<i8: 66, 83, 66, 67
// BYTECODE-SAME: runtime.features = #runtime.features<container_bitstream|class_bitstream|class_bitstream_bytecode>
// BYTECODE: simulation.recursive.export_bitstream
// BYTECODE-SAME: class_site_id = 1 : i64
// BYTECODE-SAME: simulation.class_bitstream_bytecode_function
// BYTECODE-SAME: simulation.class_bitstream_bytecode_site

// AUTO: runtime.class_bitstream_blob
// AUTO-SAME: runtime.features = #runtime.features<class_bitstream>
// AUTO: simulation.recursive.export_bitstream
// AUTO-SAME: class_site_id = 1 : i64
// AUTO-NOT: simulation.class_bitstream_bytecode_function
// AUTO-NOT: simulation.class_bitstream_bytecode_site

// The native lowering must preserve the bytecode bindings already patched into
// the class plan by the preceding encoder.  The first site is bound to bytecode
// function 2, site 8; rematerializing the plan here would replace both with -1.
// HYBRID: runtime.class_bitstream_blob = array<i8: 66, 83, 66, 67
// HYBRID-SAME: {{.*}}1, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 8, 0, 0, 0
// HYBRID-SAME: runtime.features = #runtime.features<container_bitstream|class_bitstream|class_bitstream_bytecode>
// HYBRID: llvm.call @talos_rt_v1_container_bitstream_link_anchor
// HYBRID: llvm.call @talos_rt_v1_class_bitstream_link_anchor
// HYBRID: llvm.call @talos_rt_v1_class_bitstream_bytecode_link_anchor
