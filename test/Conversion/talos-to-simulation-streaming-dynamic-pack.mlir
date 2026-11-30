// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null

// A dynamically sized stream is flattened into a runtime-sized one-bit
// container, reordered in slice-sized blocks, and grouped into the smallest
// number of destination elements. This keeps the intermediate stream's length
// and state domain explicit in executable MLIR.
// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[STREAM:.*]] = simulation.container.create
// CHECK-SAME: -> !simulation.queue<!simulation.logic<1>, 0>
// CHECK: simulation.bits.dyn_extract
// CHECK: simulation.container.write %[[STREAM]],
// CHECK: %[[DATA:.*]] = simulation.ref.load {{.*}} : !simulation.ref<!simulation.dynamic_array<i8>> -> !simulation.dynamic_array<i8>
// CHECK: %[[SLICE:.*]] = simulation.container.create
// CHECK-SAME: -> !simulation.dynamic_array<i8>
// CHECK: %[[SIZE:.*]] = simulation.container.size %[[DATA]]
// CHECK: simulation.container.read %[[DATA]]
// CHECK: simulation.container.write %[[SLICE]],
// CHECK: simulation.container.size %[[SLICE]]
// CHECK: simulation.container.read %[[SLICE]]
// CHECK: %[[NESTED:.*]] = simulation.ref.load {{.*}} : !simulation.ref<!simulation.dynamic_array<!simulation.dynamic_array<i8>>> -> !simulation.dynamic_array<!simulation.dynamic_array<i8>>
// CHECK: simulation.container.size %[[NESTED]]
// CHECK: simulation.bits.dyn_extract
// CHECK: simulation.container.write %[[STREAM]],
// CHECK: %[[INNER:.*]] = simulation.container.read %[[NESTED]]
// CHECK: simulation.container.size %[[INNER]]
// CHECK: simulation.bits.dyn_extract
// CHECK: simulation.container.write %[[STREAM]],
// CHECK: simulation.logic.dyn_extract
// CHECK: simulation.container.write %[[STREAM]],
// CHECK: %[[STREAM_WIDTH:.*]] = simulation.container.size %[[STREAM]]
// CHECK: %[[REORDERED:.*]] = simulation.container.create
// CHECK: %[[REORDER_WIDTH:.*]] = simulation.container.size %[[STREAM]]
// CHECK: arith.divui %[[REORDER_WIDTH]],
// CHECK: simulation.container.read %[[STREAM]]
// CHECK: simulation.container.write %[[REORDERED]],
// CHECK: arith.divui %[[STREAM_WIDTH]],
// CHECK: arith.remui %[[STREAM_WIDTH]],
// CHECK: arith.cmpi ne
// CHECK: %[[PACKET:.*]] = simulation.container.create
// CHECK: %[[PACKET_COPY:.*]] = simulation.container.clone %[[PACKET]]
// CHECK: simulation.ref.store %[[PACKET_COPY]]
// A fixed-width stream assigned to a queue takes the same dynamic-target path.
// CHECK: %[[PAD_STREAM:.*]] = simulation.container.create
// CHECK-SAME: -> !simulation.queue<!simulation.logic<1>, 0>
// CHECK: simulation.container.write %[[PACKET]],
// CHECK: simulation.logic.dyn_extract
// CHECK: simulation.container.write %[[PAD_STREAM]],
// CHECK: %[[PAD_WIDTH:.*]] = simulation.container.size %[[PAD_STREAM]]
// CHECK: %[[PAD_PACKET:.*]] = simulation.container.create
// CHECK: %[[PAD_COPY:.*]] = simulation.container.clone %[[PAD_PACKET]]
// CHECK: simulation.ref.store %[[PAD_COPY]]
// CHECK: simulation.container.read %[[PAD_STREAM]]
// CHECK: simulation.container.write %[[PAD_PACKET]],
// A one-bit destination reuses the converted bit directly; an equal-width
// arith.extui is invalid and must never be constructed.
// CHECK: %[[BIT_PACKET:.*]] = simulation.container.create
// CHECK-SAME: -> !simulation.queue<i1, 0>
// CHECK: %[[PACKED_BIT:.*]] = simulation.logic.to_bits
// CHECK-NOT: arith.extui {{.*}} : i1 to i1
// CHECK: simulation.container.write %[[BIT_PACKET]], {{.*}}, %[[PACKED_BIT]]
// A runtime-sized stream may target a fixed packed value when it fits. The
// conversion pads on the right and diagnoses an oversized stream at runtime.
// CHECK: %[[FIXED_STREAM:.*]] = simulation.container.create
// CHECK: %[[FIXED_WIDTH:.*]] = simulation.container.size %[[FIXED_STREAM]]
// CHECK: %[[FITS:.*]] = arith.cmpi ule, %[[FIXED_WIDTH]], {{.*}} : i64
// CHECK: cf.cond_br %[[FITS]]
// CHECK: simulation.container.read %[[FIXED_STREAM]]
// CHECK: simulation.ref.store
// CHECK: simulation.fatal
// Strings participate recursively as dynamic arrays of bytes. A string target
// greedily receives the runtime stream in eight-bit elements.
// CHECK: simulation.container.read {{.*}} : {{.*}} -> !simulation.string
// CHECK: simulation.string.length
// CHECK: simulation.string.getc
// CHECK: simulation.ref.store
// CHECK: %[[JOINED_BYTE:.*]] = simulation.string.from_packed
// CHECK: simulation.string.concat {{.*}}%[[JOINED_BYTE]]
// CHECK-NOT: talos.sv.

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.dynamic_pack <{definition_kind = 0 : i32, hierarchical_name = "dynamic_pack", name = "dynamic_pack", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.dynamic_pack <{hierarchical_name = "dynamic_pack", is_uninstantiated = false, name = "dynamic_pack", node_id = 3 : i64, referenced_path = "dynamic_pack", referenced_symbol = @s0.dynamic_pack}> {
      talos.sv.symbol.instance_body @s4.dynamic_pack <{hierarchical_name = "dynamic_pack", name = "dynamic_pack", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.header <{hierarchical_name = "dynamic_pack.header", lifetime = 1 : i32, name = "header", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @s6.data <{hierarchical_name = "dynamic_pack.data", lifetime = 1 : i32, name = "data", node_id = 6 : i64, semantic_type = !talos.dynarray<!talos.integral<8, true, false, 7 : 0, byte>>}> {
        }
        talos.sv.symbol.variable @s16.nested <{hierarchical_name = "dynamic_pack.nested", lifetime = 1 : i32, name = "nested", node_id = 16 : i64, semantic_type = !talos.dynarray<!talos.dynarray<!talos.integral<8, true, false, 7 : 0, byte>>>}> {
        }
        talos.sv.symbol.variable @s18.state <{hierarchical_name = "dynamic_pack.state", lifetime = 1 : i32, name = "state", node_id = 18 : i64, semantic_type = !talos.integral<4, false, true, 3 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.packet <{hierarchical_name = "dynamic_pack.packet", lifetime = 1 : i32, name = "packet", node_id = 7 : i64, semantic_type = !talos.queue<!talos.integral<8, true, false, 7 : 0, byte>, 0>}> {
        }
        talos.sv.symbol.variable @s30.bits <{hierarchical_name = "dynamic_pack.bits", lifetime = 1 : i32, name = "bits", node_id = 30 : i64, semantic_type = !talos.queue<!talos.integral<1, false, false, 0 : 0, bit>, 0>}> {
        }
        talos.sv.symbol.variable @s37.fixed <{hierarchical_name = "dynamic_pack.fixed", lifetime = 1 : i32, name = "fixed", node_id = 37 : i64, semantic_type = !talos.integral<64, false, true, 63 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s44.parts <{hierarchical_name = "dynamic_pack.parts", lifetime = 1 : i32, name = "parts", node_id = 44 : i64, semantic_type = !talos.queue<!talos.string, 0>}> {
        }
        talos.sv.symbol.variable @s45.joined <{hierarchical_name = "dynamic_pack.joined", lifetime = 1 : i32, name = "joined", node_id = 45 : i64, semantic_type = !talos.string}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "dynamic_pack", node_id = 8 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.queue<!talos.integral<8, true, false, 7 : 0, byte>, 0>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "dynamic_pack.packet", referenced_symbol = @s1.$root::@s3.dynamic_pack::@s4.dynamic_pack::@s7.packet, semantic_type = !talos.queue<!talos.integral<8, true, false, 7 : 0, byte>, 0>}> attributes {is_signed = false} {
              }
              talos.sv.expression.conversion <{node_id = 12 : i64, semantic_type = !talos.queue<!talos.integral<8, true, false, 7 : 0, byte>, 0>}> attributes {is_signed = false} {
                talos.sv.expression.streaming <{bitstream_width = 36 : i64, is_fixed_size = false, node_id = 13 : i64, semantic_type = !talos.void, slice_size = 8 : i64, stream_count = 4 : i64, stream_with_flags = array<i64: 0, 1, 0, 0>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "dynamic_pack.header", referenced_symbol = @s1.$root::@s3.dynamic_pack::@s4.dynamic_pack::@s5.header, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "dynamic_pack.data", referenced_symbol = @s1.$root::@s3.dynamic_pack::@s4.dynamic_pack::@s6.data, semantic_type = !talos.dynarray<!talos.integral<8, true, false, 7 : 0, byte>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.range_select <{node_id = 26 : i64, selection_kind = 1 : i32, semantic_type = !talos.queue<!talos.integral<8, true, false, 7 : 0, byte>, 0>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "dynamic_pack.data", referenced_symbol = @s1.$root::@s3.dynamic_pack::@s4.dynamic_pack::@s6.data, semantic_type = !talos.dynarray<!talos.integral<8, true, false, 7 : 0, byte>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 28 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 29 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "dynamic_pack.nested", referenced_symbol = @s1.$root::@s3.dynamic_pack::@s4.dynamic_pack::@s16.nested, semantic_type = !talos.dynarray<!talos.dynarray<!talos.integral<8, true, false, 7 : 0, byte>>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "dynamic_pack.state", referenced_symbol = @s1.$root::@s3.dynamic_pack::@s4.dynamic_pack::@s18.state, semantic_type = !talos.integral<4, false, true, 3 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !talos.queue<!talos.integral<8, true, false, 7 : 0, byte>, 0>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "dynamic_pack.packet", referenced_symbol = @s1.$root::@s3.dynamic_pack::@s4.dynamic_pack::@s7.packet, semantic_type = !talos.queue<!talos.integral<8, true, false, 7 : 0, byte>, 0>}> attributes {is_signed = false} {
              }
              talos.sv.expression.conversion <{node_id = 23 : i64, semantic_type = !talos.queue<!talos.integral<8, true, false, 7 : 0, byte>, 0>}> attributes {is_signed = false} {
                talos.sv.expression.streaming <{bitstream_width = 4 : i64, is_fixed_size = true, node_id = 24 : i64, semantic_type = !talos.void, slice_size = 0 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 0>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "dynamic_pack.state", referenced_symbol = @s1.$root::@s3.dynamic_pack::@s4.dynamic_pack::@s18.state, semantic_type = !talos.integral<4, false, true, 3 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !talos.queue<!talos.integral<1, false, false, 0 : 0, bit>, 0>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "dynamic_pack.bits", referenced_symbol = @s1.$root::@s3.dynamic_pack::@s4.dynamic_pack::@s30.bits, semantic_type = !talos.queue<!talos.integral<1, false, false, 0 : 0, bit>, 0>}> attributes {is_signed = false} {
              }
              talos.sv.expression.conversion <{node_id = 34 : i64, semantic_type = !talos.queue<!talos.integral<1, false, false, 0 : 0, bit>, 0>}> attributes {is_signed = false} {
                talos.sv.expression.streaming <{bitstream_width = 4 : i64, is_fixed_size = true, node_id = 35 : i64, semantic_type = !talos.void, slice_size = 0 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 0>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "dynamic_pack.state", referenced_symbol = @s1.$root::@s3.dynamic_pack::@s4.dynamic_pack::@s18.state, semantic_type = !talos.integral<4, false, true, 3 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 38 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 39 : i64, semantic_type = !talos.integral<64, false, true, 63 : 0, logic>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "dynamic_pack.fixed", referenced_symbol = @s1.$root::@s3.dynamic_pack::@s4.dynamic_pack::@s37.fixed, semantic_type = !talos.integral<64, false, true, 63 : 0, logic>}> attributes {is_signed = false} {
              }
              talos.sv.expression.conversion <{node_id = 43 : i64, semantic_type = !talos.integral<64, false, true, 63 : 0, logic>}> attributes {is_signed = false} {
                talos.sv.expression.streaming <{bitstream_width = 0 : i64, is_fixed_size = false, node_id = 41 : i64, semantic_type = !talos.void, slice_size = 0 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 0>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "dynamic_pack.data", referenced_symbol = @s1.$root::@s3.dynamic_pack::@s4.dynamic_pack::@s6.data, semantic_type = !talos.dynarray<!talos.integral<8, true, false, 7 : 0, byte>>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 46 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 47 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "dynamic_pack.joined", referenced_symbol = @s1.$root::@s3.dynamic_pack::@s4.dynamic_pack::@s45.joined, semantic_type = !talos.string}> attributes {is_signed = false} {
              }
              talos.sv.expression.conversion <{node_id = 49 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                talos.sv.expression.streaming <{bitstream_width = 0 : i64, is_fixed_size = false, node_id = 50 : i64, semantic_type = !talos.void, slice_size = 0 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 0>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "dynamic_pack.parts", referenced_symbol = @s1.$root::@s3.dynamic_pack::@s4.dynamic_pack::@s44.parts, semantic_type = !talos.queue<!talos.string, 0>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}
