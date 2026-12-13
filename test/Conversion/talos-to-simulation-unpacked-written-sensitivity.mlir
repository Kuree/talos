// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1(b) excludes from the implicit sensitivity of
// always_comb only the expressions it also writes, compared by longest static
// prefix (11.5.3). Writing one part of an unpacked array leaves the process
// sensitive to every other part it reads.

!logic = !talos.integral<1, false, true, 0 : 0, logic>
!nibble = !talos.ranged_packed_array<3 : 0 x !logic>
!record = !talos.source_aggregate<"top", true, false, false, false, false, false, 8, 8, 8, 0, [
  {name = "high", ordinal = 0 : i32, packed_offset = 4 : i64, type = !nibble},
  {name = "low", ordinal = 1 : i32, packed_offset = 0 : i64, type = !nibble}]>
!array = !talos.ranged_unpacked_array<0 : 3 x !record>
!slice_low = !talos.ranged_unpacked_array<0 : 1 x !record>
!slice_high = !talos.ranged_unpacked_array<2 : 3 x !record>
!memory = !talos.ranged_unpacked_array<0 : 99 x !nibble>
!banks = !talos.ranged_unpacked_array<0 : 1 x !memory>
!tagged = !talos.source_aggregate<"top", false, true, true, false, false, false, 0, 8, 8, 0, [
  {name = "whole", ordinal = 0 : i32, packed_offset = 0 : i64, type = !record},
  {name = "half", ordinal = 1 : i32, packed_offset = 0 : i64, type = !nibble}]>
!index = !talos.integral<32, true, false, 31 : 0, int>
!sim_nibble = !simulation.packed_array<3 : 0 x !simulation.logic<1>>
!sim_record = !simulation.packed_struct<[
  #simulation.field<name = "high", type = !sim_nibble, ordinal = 0, packedOffset = 4>,
  #simulation.field<name = "low", type = !sim_nibble, ordinal = 1, packedOffset = 0>]>
!sim_array = !simulation.unpacked_array<0 : 3 x !sim_record>
!sim_memory = !simulation.unpacked_array<0 : 99 x !sim_nibble>
!sim_banks = !simulation.unpacked_array<0 : 1 x !sim_memory>
!sim_tagged = !simulation.unpacked_union<fields = [
  #simulation.field<name = "whole", type = !sim_record, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "half", type = !sim_nibble, ordinal = 1, packedOffset = 0>], isTagged = true>
!arr_ref = !simulation.ref<!sim_array>
!tag_ref = !simulation.ref<!sim_tagged>
!mem_ref = !simulation.ref<!sim_memory>
!bank_ref = !simulation.ref<!sim_banks>
!idx_ref = !simulation.ref<i32>

module {
  simulation.design @unpacked_written_sensitivity {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !sim_array design hierarchy "top.m"
    simulation.storage.decl 1 in 0 : i32 design hierarchy "top.i"
    simulation.storage.decl 2 in 0 : !sim_memory design hierarchy "top.mem"
    simulation.storage.decl 3 in 0 : !sim_banks design hierarchy "top.banks"
    simulation.storage.decl 4 in 0 : !sim_tagged design hierarchy "top.u"
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.field"
    simulation.code_unit.decl 2 in 0 always_latch hierarchy "top.slice"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "top.dynamic_read"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "top.dynamic_write"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "top.large_array"
    simulation.code_unit.decl 6 in 0 always_comb hierarchy "top.large_array_nonblocking"
    simulation.code_unit.decl 7 in 0 always_comb hierarchy "top.bank"
    simulation.code_unit.decl 8 in 0 always_latch hierarchy "top.tagged"
    simulation.code_unit.decl 9 in 0 always_latch hierarchy "top.tagged_nonblocking"

    // m[1].low = m[1].high
    // CHECK-LABEL: simulation.func @field(
    // CHECK: simulation.ref.store %{{.*}} to
    // CHECK-NEXT: %[[ELEMENT:.*]] = simulation.ref.subelement %arg1{{\[}}[1]]
    // CHECK-NEXT: %[[HIGH:.*]] = simulation.ref.extract %[[ELEMENT]] from 4 : {{.*}} -> !simulation.ref<!simulation.logic<4>>
    // CHECK-NEXT: simulation.suspend.change %[[HIGH]] to
    simulation.func @field(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %m: !arr_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.m", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
        talos.sv.expression.assignment <{node_id = 10 : i64, assignment_kind = 0 : i32, semantic_type = !nibble}> attributes {is_signed = false} {
          talos.sv.expression.member_access <{node_id = 4 : i64, referenced_path = "top.low", referenced_symbol = @low, semantic_type = !nibble}> attributes {field_ordinal = 1 : i64} {
            talos.sv.expression.element_select <{node_id = 3 : i64, semantic_type = !record}> {
              talos.sv.expression.named_value <{node_id = 1 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
              talos.sv.expression.integer_literal <{node_id = 2 : i64, constant_value = "1", semantic_type = !index}> attributes {is_signed = true} {}
            }
          }
          talos.sv.expression.member_access <{node_id = 8 : i64, referenced_path = "top.high", referenced_symbol = @high, semantic_type = !nibble}> attributes {field_ordinal = 0 : i64} {
            talos.sv.expression.element_select <{node_id = 7 : i64, semantic_type = !record}> {
              talos.sv.expression.named_value <{node_id = 5 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
              talos.sv.expression.integer_literal <{node_id = 6 : i64, constant_value = "1", semantic_type = !index}> attributes {is_signed = true} {}
            }
          }
        }
      }
      simulation.return
    }

    // m[2:3] = m[0:1]
    // CHECK-LABEL: simulation.func @slice(
    // CHECK: simulation.ref.store %{{.*}} to
    // CHECK: simulation.ref.store %{{.*}} to
    // CHECK-NEXT: %[[FIRST:.*]] = simulation.ref.subelement %arg1{{\[}}[0]]
    // CHECK-NEXT: %[[SECOND:.*]] = simulation.ref.subelement %arg1{{\[}}[1]]
    // CHECK-NEXT: simulation.suspend.any %[[FIRST]], %[[SECOND]] edges [0, 0] to
    simulation.func @slice(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %m: !arr_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 6 : i32, code_unit_id = 2 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.m", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
        talos.sv.expression.assignment <{node_id = 20 : i64, assignment_kind = 0 : i32, semantic_type = !slice_high}> attributes {is_signed = false} {
          talos.sv.expression.range_select <{node_id = 14 : i64, selection_kind = 0 : i32, semantic_type = !slice_high}> {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
            talos.sv.expression.integer_literal <{node_id = 12 : i64, constant_value = "2", semantic_type = !index}> attributes {is_signed = true} {}
            talos.sv.expression.integer_literal <{node_id = 13 : i64, constant_value = "3", semantic_type = !index}> attributes {is_signed = true} {}
          }
          talos.sv.expression.range_select <{node_id = 18 : i64, selection_kind = 0 : i32, semantic_type = !slice_low}> {
            talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
            talos.sv.expression.integer_literal <{node_id = 16 : i64, constant_value = "0", semantic_type = !index}> attributes {is_signed = true} {}
            talos.sv.expression.integer_literal <{node_id = 17 : i64, constant_value = "1", semantic_type = !index}> attributes {is_signed = true} {}
          }
        }
      }
      simulation.return
    }

    // m[1] = m[i]: the prefix read is m, all of it except the written m[1].
    // CHECK-LABEL: simulation.func @dynamic_read(
    // CHECK: simulation.ref.store %{{.*}} to
    // CHECK-NEXT: %[[E0:.*]] = simulation.ref.subelement %arg1{{\[}}[0]]
    // CHECK-NEXT: %[[E2:.*]] = simulation.ref.subelement %arg1{{\[}}[2]]
    // CHECK-NEXT: %[[E3:.*]] = simulation.ref.subelement %arg1{{\[}}[3]]
    // CHECK-NEXT: simulation.suspend.any %arg2, %[[E0]], %[[E2]], %[[E3]] edges [0, 0, 0, 0] to
    simulation.func @dynamic_read(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %m: !arr_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %i: !idx_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.m", argument = 1, kind = direct, copyOut = false>, #simulation.argument_binding<path = "top.i", argument = 2, kind = direct, copyOut = false>]} {
      talos.sv.statement.expression_statement <{node_id = 27 : i64}> {
        talos.sv.expression.assignment <{node_id = 28 : i64, assignment_kind = 0 : i32, semantic_type = !record}> attributes {is_signed = false} {
          talos.sv.expression.element_select <{node_id = 23 : i64, semantic_type = !record}> {
            talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
            talos.sv.expression.integer_literal <{node_id = 22 : i64, constant_value = "1", semantic_type = !index}> attributes {is_signed = true} {}
          }
          talos.sv.expression.element_select <{node_id = 26 : i64, semantic_type = !record}> {
            talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
            talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.i", referenced_symbol = @i, semantic_type = !index}> {}
          }
        }
      }
      simulation.return
    }

    // m[i] = m[0]: the prefix written is m, which covers the read of m[0].
    // CHECK-LABEL: simulation.func @dynamic_write(
    // CHECK: simulation.suspend.change %arg2 to
    simulation.func @dynamic_write(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %m: !arr_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %i: !idx_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.m", argument = 1, kind = direct, copyOut = false>, #simulation.argument_binding<path = "top.i", argument = 2, kind = direct, copyOut = false>]} {
      talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
        talos.sv.expression.assignment <{node_id = 36 : i64, assignment_kind = 0 : i32, semantic_type = !record}> attributes {is_signed = false} {
          talos.sv.expression.element_select <{node_id = 31 : i64, semantic_type = !record}> {
            talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
            talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.i", referenced_symbol = @i, semantic_type = !index}> {}
          }
          talos.sv.expression.element_select <{node_id = 34 : i64, semantic_type = !record}> {
            talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
            talos.sv.expression.integer_literal <{node_id = 33 : i64, constant_value = "0", semantic_type = !index}> attributes {is_signed = true} {}
          }
        }
      }
      simulation.return
    }

    // mem[1] = mem[i]: 99 separate views are too many, so the array is watched
    // whole, by a wait that the process's own store of mem[1] cannot wake.
    // CHECK-LABEL: simulation.func @large_array(
    // CHECK: simulation.ref.store %{{.*}} to
    // CHECK-NEXT: simulation.suspend.any %arg1, %arg2 edges [0, 0] to {{.*}} {schedule.procedural_event_wait}
    simulation.func @large_array(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %mem: !mem_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %i: !idx_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.mem", argument = 1, kind = direct, copyOut = false>, #simulation.argument_binding<path = "top.i", argument = 2, kind = direct, copyOut = false>]} {
      talos.sv.statement.expression_statement <{node_id = 43 : i64}> {
        talos.sv.expression.assignment <{node_id = 44 : i64, assignment_kind = 0 : i32, semantic_type = !nibble}> attributes {is_signed = false} {
          talos.sv.expression.element_select <{node_id = 39 : i64, semantic_type = !nibble}> {
            talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.mem", referenced_symbol = @mem, semantic_type = !memory}> {}
            talos.sv.expression.integer_literal <{node_id = 38 : i64, constant_value = "1", semantic_type = !index}> attributes {is_signed = true} {}
          }
          talos.sv.expression.element_select <{node_id = 42 : i64, semantic_type = !nibble}> {
            talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.mem", referenced_symbol = @mem, semantic_type = !memory}> {}
            talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.i", referenced_symbol = @i, semantic_type = !index}> {}
          }
        }
      }
      simulation.return
    }

    // mem[1] <= mem[i]: the update comes when the process already waits, so it
    // has to watch every element except mem[1], however many there are.
    // CHECK-LABEL: simulation.func @large_array_nonblocking(
    // CHECK: %[[N0:.*]] = simulation.ref.subelement %arg1{{\[}}[0]]
    // CHECK-NEXT: %[[N2:.*]] = simulation.ref.subelement %arg1{{\[}}[2]]
    // CHECK: %[[N99:.*]] = simulation.ref.subelement %arg1{{\[}}[99]]
    // CHECK-NEXT: simulation.suspend.any %arg2, %[[N0]], %[[N2]], {{.*}}, %[[N99]] edges
    // CHECK-NOT: schedule.procedural_event_wait
    simulation.func @large_array_nonblocking(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %mem: !mem_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %i: !idx_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 4 : i32, code_unit_id = 6 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.mem", argument = 1, kind = direct, copyOut = false>, #simulation.argument_binding<path = "top.i", argument = 2, kind = direct, copyOut = false>]} {
      talos.sv.statement.expression_statement <{node_id = 51 : i64}> {
        talos.sv.expression.assignment <{node_id = 52 : i64, assignment_kind = 1 : i32, semantic_type = !nibble}> attributes {is_signed = false} {
          talos.sv.expression.element_select <{node_id = 47 : i64, semantic_type = !nibble}> {
            talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.mem", referenced_symbol = @mem, semantic_type = !memory}> {}
            talos.sv.expression.integer_literal <{node_id = 46 : i64, constant_value = "1", semantic_type = !index}> attributes {is_signed = true} {}
          }
          talos.sv.expression.element_select <{node_id = 50 : i64, semantic_type = !nibble}> {
            talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.mem", referenced_symbol = @mem, semantic_type = !memory}> {}
            talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.i", referenced_symbol = @i, semantic_type = !index}> {}
          }
        }
      }
      simulation.return
    }

    // banks[1][i] = banks[0][i]: the prefixes are banks[1] and banks[0].
    // CHECK-LABEL: simulation.func @bank(
    // CHECK: simulation.ref.store %{{.*}} to
    // CHECK-NEXT: %[[BANK:.*]] = simulation.ref.subelement %arg1{{\[}}[0]]
    // CHECK-NEXT: simulation.suspend.any %arg2, %[[BANK]] edges [0, 0] to
    simulation.func @bank(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %banks: !bank_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %i: !idx_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 4 : i32, code_unit_id = 7 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.banks", argument = 1, kind = direct, copyOut = false>, #simulation.argument_binding<path = "top.i", argument = 2, kind = direct, copyOut = false>]} {
      talos.sv.statement.expression_statement <{node_id = 63 : i64}> {
        talos.sv.expression.assignment <{node_id = 64 : i64, assignment_kind = 0 : i32, semantic_type = !nibble}> attributes {is_signed = false} {
          talos.sv.expression.element_select <{node_id = 57 : i64, semantic_type = !nibble}> {
            talos.sv.expression.element_select <{node_id = 55 : i64, semantic_type = !memory}> {
              talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.banks", referenced_symbol = @banks, semantic_type = !banks}> {}
              talos.sv.expression.integer_literal <{node_id = 54 : i64, constant_value = "1", semantic_type = !index}> attributes {is_signed = true} {}
            }
            talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.i", referenced_symbol = @i, semantic_type = !index}> {}
          }
          talos.sv.expression.element_select <{node_id = 62 : i64, semantic_type = !nibble}> {
            talos.sv.expression.element_select <{node_id = 60 : i64, semantic_type = !memory}> {
              talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "top.banks", referenced_symbol = @banks, semantic_type = !banks}> {}
              talos.sv.expression.integer_literal <{node_id = 59 : i64, constant_value = "0", semantic_type = !index}> attributes {is_signed = true} {}
            }
            talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "top.i", referenced_symbol = @i, semantic_type = !index}> {}
          }
        }
      }
      simulation.return
    }

    // u.whole.low = u.whole.high: the tag belongs to every member of u, so u is
    // watched whole. The process writes a part of it and must not wake itself.
    // CHECK-LABEL: simulation.func @tagged(
    // CHECK: simulation.suspend.change %arg1 to {{.*}} {schedule.procedural_event_wait}
    simulation.func @tagged(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %u: !tag_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 6 : i32, code_unit_id = 8 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.u", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.expression_statement <{node_id = 76 : i64}> {
        talos.sv.expression.assignment <{node_id = 77 : i64, assignment_kind = 0 : i32, semantic_type = !nibble}> attributes {is_signed = false} {
          talos.sv.expression.member_access <{node_id = 72 : i64, referenced_path = "top.low", referenced_symbol = @low, semantic_type = !nibble}> attributes {field_ordinal = 1 : i64} {
            talos.sv.expression.member_access <{node_id = 71 : i64, referenced_path = "top.whole", referenced_symbol = @whole, semantic_type = !record}> attributes {field_ordinal = 0 : i64} {
              talos.sv.expression.named_value <{node_id = 70 : i64, referenced_path = "top.u", referenced_symbol = @u, semantic_type = !tagged}> {}
            }
          }
          talos.sv.expression.member_access <{node_id = 75 : i64, referenced_path = "top.high", referenced_symbol = @high, semantic_type = !nibble}> attributes {field_ordinal = 0 : i64} {
            talos.sv.expression.member_access <{node_id = 74 : i64, referenced_path = "top.whole", referenced_symbol = @whole, semantic_type = !record}> attributes {field_ordinal = 0 : i64} {
              talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "top.u", referenced_symbol = @u, semantic_type = !tagged}> {}
            }
          }
        }
      }
      simulation.return
    }

    // u.whole.low <= u.whole.high: the update arrives while the process waits,
    // so it would wake the process again and again. u is not watched.
    // CHECK-LABEL: simulation.func @tagged_nonblocking(
    // CHECK-NOT: simulation.suspend.change %arg1
    simulation.func @tagged_nonblocking(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %u: !tag_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 6 : i32, code_unit_id = 9 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.u", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.expression_statement <{node_id = 86 : i64}> {
        talos.sv.expression.assignment <{node_id = 87 : i64, assignment_kind = 1 : i32, semantic_type = !nibble}> attributes {is_signed = false} {
          talos.sv.expression.member_access <{node_id = 82 : i64, referenced_path = "top.low", referenced_symbol = @low, semantic_type = !nibble}> attributes {field_ordinal = 1 : i64} {
            talos.sv.expression.member_access <{node_id = 81 : i64, referenced_path = "top.whole", referenced_symbol = @whole, semantic_type = !record}> attributes {field_ordinal = 0 : i64} {
              talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "top.u", referenced_symbol = @u, semantic_type = !tagged}> {}
            }
          }
          talos.sv.expression.member_access <{node_id = 85 : i64, referenced_path = "top.high", referenced_symbol = @high, semantic_type = !nibble}> attributes {field_ordinal = 0 : i64} {
            talos.sv.expression.member_access <{node_id = 84 : i64, referenced_path = "top.whole", referenced_symbol = @whole, semantic_type = !record}> attributes {field_ordinal = 0 : i64} {
              talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "top.u", referenced_symbol = @u, semantic_type = !tagged}> {}
            }
          }
        }
      }
      simulation.return
    }
  }
}
