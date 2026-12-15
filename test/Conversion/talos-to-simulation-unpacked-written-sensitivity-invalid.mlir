// RUN: talos-opt %s --split-input-file --verify-diagnostics --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))'

// IEEE 1800-2023 9.2.2.2.1(b) keeps a process sensitive to what it reads and
// does not write. A nonblocking update of the part it writes arrives while the
// process already waits. When the rest cannot be watched without that part,
// watching it would wake the process on its own update and not watching it
// would miss other writers: the compile stops instead.

// u.whole.low <= u.whole.high: reading a member of a tagged union depends on
// the tag (11.9), so u is watched whole, with the part the process writes.

!logic = !talos.integral<1, false, true, 0 : 0, logic>
!nibble = !talos.ranged_packed_array<3 : 0 x !logic>
!record = !talos.source_aggregate<"top", true, false, false, false, false, false, 8, 8, 8, 0, [
  {name = "high", ordinal = 0 : i32, packed_offset = 4 : i64, type = !nibble},
  {name = "low", ordinal = 1 : i32, packed_offset = 0 : i64, type = !nibble}]>
!tagged = !talos.source_aggregate<"top", false, true, true, false, false, false, 0, 8, 8, 0, [
  {name = "whole", ordinal = 0 : i32, packed_offset = 0 : i64, type = !record},
  {name = "half", ordinal = 1 : i32, packed_offset = 0 : i64, type = !nibble}]>
!sim_nibble = !simulation.packed_array<3 : 0 x !simulation.logic<1>>
!sim_record = !simulation.packed_struct<[
  #simulation.field<name = "high", type = !sim_nibble, ordinal = 0, packedOffset = 4>,
  #simulation.field<name = "low", type = !sim_nibble, ordinal = 1, packedOffset = 0>]>
!sim_tagged = !simulation.unpacked_union<fields = [
  #simulation.field<name = "whole", type = !sim_record, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "half", type = !sim_nibble, ordinal = 1, packedOffset = 0>], isTagged = true>
!tag_ref = !simulation.ref<!sim_tagged>

module {
  simulation.design @tagged_nonblocking {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !sim_tagged design hierarchy "top.u"
    simulation.code_unit.decl 1 in 0 always_latch hierarchy "top.tagged_nonblocking"

    // expected-error@+1 {{a process with implicit sensitivity writes a part of a variable with a nonblocking assignment and reads another part that cannot be watched separately}}
    simulation.func @tagged_nonblocking(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %u: !tag_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 6 : i32, code_unit_id = 1 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.u", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.expression_statement <{node_id = 6 : i64}> {
        talos.sv.expression.assignment <{node_id = 7 : i64, assignment_kind = 1 : i32, semantic_type = !nibble}> attributes {is_signed = false} {
          talos.sv.expression.member_access <{node_id = 2 : i64, referenced_path = "top.low", referenced_symbol = @low, semantic_type = !nibble}> attributes {field_ordinal = 1 : i64} {
            talos.sv.expression.member_access <{node_id = 1 : i64, referenced_path = "top.whole", referenced_symbol = @whole, semantic_type = !record}> attributes {field_ordinal = 0 : i64} {
              talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "top.u", referenced_symbol = @u, semantic_type = !tagged}> {}
            }
          }
          talos.sv.expression.member_access <{node_id = 5 : i64, referenced_path = "top.high", referenced_symbol = @high, semantic_type = !nibble}> attributes {field_ordinal = 0 : i64} {
            talos.sv.expression.member_access <{node_id = 4 : i64, referenced_path = "top.whole", referenced_symbol = @whole, semantic_type = !record}> attributes {field_ordinal = 0 : i64} {
              talos.sv.expression.named_value <{node_id = 3 : i64, referenced_path = "top.u", referenced_symbol = @u, semantic_type = !tagged}> {}
            }
          }
        }
      }
      simulation.return
    }
  }
}

// -----

// mem[1] <= mem[i] in a memory of 5000 elements: watching every element but
// mem[1] takes more views than the lowering makes for one variable.

!logic = !talos.integral<1, false, true, 0 : 0, logic>
!nibble = !talos.ranged_packed_array<3 : 0 x !logic>
!memory = !talos.ranged_unpacked_array<0 : 4999 x !nibble>
!index = !talos.integral<32, true, false, 31 : 0, int>
!sim_nibble = !simulation.packed_array<3 : 0 x !simulation.logic<1>>
!sim_memory = !simulation.unpacked_array<0 : 4999 x !sim_nibble>
!mem_ref = !simulation.ref<!sim_memory>
!idx_ref = !simulation.ref<i32>

module {
  simulation.design @large_array_nonblocking {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !sim_memory design hierarchy "top.mem"
    simulation.storage.decl 1 in 0 : i32 design hierarchy "top.i"
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.large_array_nonblocking"

    // expected-error@+1 {{a process with implicit sensitivity writes a part of a variable with a nonblocking assignment and reads another part that cannot be watched separately}}
    simulation.func @large_array_nonblocking(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %mem: !mem_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %i: !idx_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.mem", argument = 1, kind = direct, copyOut = false>, #simulation.argument_binding<path = "top.i", argument = 2, kind = direct, copyOut = false>]} {
      talos.sv.statement.expression_statement <{node_id = 6 : i64}> {
        talos.sv.expression.assignment <{node_id = 7 : i64, assignment_kind = 1 : i32, semantic_type = !nibble}> attributes {is_signed = false} {
          talos.sv.expression.element_select <{node_id = 2 : i64, semantic_type = !nibble}> {
            talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "top.mem", referenced_symbol = @mem, semantic_type = !memory}> {}
            talos.sv.expression.integer_literal <{node_id = 1 : i64, constant_value = "1", semantic_type = !index}> attributes {is_signed = true} {}
          }
          talos.sv.expression.element_select <{node_id = 5 : i64, semantic_type = !nibble}> {
            talos.sv.expression.named_value <{node_id = 3 : i64, referenced_path = "top.mem", referenced_symbol = @mem, semantic_type = !memory}> {}
            talos.sv.expression.named_value <{node_id = 4 : i64, referenced_path = "top.i", referenced_symbol = @i, semantic_type = !index}> {}
          }
        }
      }
      simulation.return
    }
  }
}
