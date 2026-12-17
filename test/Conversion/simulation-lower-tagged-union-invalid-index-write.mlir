// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// IEEE 1800-2023 7.4.5: writing to an array with an invalid index performs no
// operation, so the tag check of a write to a tagged union member selected
// through an index (11.9) passes when the index selects no element: one out
// of the fixed range, or at or past the size of a dynamic array. A queue write
// at index Q.size() appends (7.10.1), so that element exists and is checked.
// A compound assignment reads its target first (11.4.1) and keeps the check
// of that read.
//
//   fixed[j].s.x = 7;   q[j].s.x = 7;   d[j].s.x = 7;   fixed[j].s.x += 7;
//   fixed[fixed[j].s.x++].i = 7;
//   r = $sscanf("5", "%d", fixed[j].s.x);
//
// A scanned destination is only written, like the target of a plain
// assignment.
//
// An increment in the index of a plain write reads its own target, so its
// check stays.

!int = !talos.integral<32, true, false, 31 : 0, int>
!integer = !talos.integral<32, true, true, 31 : 0, integer>
!str1 = !talos.ranged_packed_array<7 : 0 x
    !talos.integral<1, false, false, 0 : 0, bit>>
!str2 = !talos.ranged_packed_array<15 : 0 x
    !talos.integral<1, false, false, 0 : 0, bit>>
!pair = !talos.source_aggregate<"top", false, false, false, false, false, false,
    0, 64, 64, 0, [
      {name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, type = !int},
      {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, type = !int}
    ]>
!tagged = !talos.source_aggregate<"top", false, true, true, false, false, false,
    0, 64, 64, 0, [
      {name = "i", ordinal = 0 : i32, packed_offset = 0 : i64, type = !int},
      {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, type = !pair}
    ]>
!fixed = !talos.ranged_unpacked_array<0 : 1 x !tagged>
!queue = !talos.queue<!tagged, 0>
!dyn = !talos.dynarray<!tagged>
!sim_tagged = !simulation.unpacked_union<fields = [
    #simulation.field<name = "i", type = i32, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "s", type = !simulation.unpacked_struct<[
        #simulation.field<name = "x", type = i32, ordinal = 0,
            packedOffset = 0>,
        #simulation.field<name = "y", type = i32, ordinal = 1,
            packedOffset = 0>]>, ordinal = 1, packedOffset = 0>
  ], isTagged = true>
!sim_fixed = !simulation.unpacked_array<0 : 1 x !sim_tagged>
!sim_queue = !simulation.queue<!sim_tagged, 0>
!sim_dyn = !simulation.dynamic_array<!sim_tagged>

module {
  simulation.design @tagged_index_write {
    simulation.scope.decl 0
    simulation.code_unit.decl 9300001 in 0 initial
        hierarchy "test.tagged_index_write.9300001"
    simulation.code_unit.decl 9300002 in 0 initial
        hierarchy "test.tagged_index_write.9300002"
    simulation.code_unit.decl 9300003 in 0 initial
        hierarchy "test.tagged_index_write.9300003"
    simulation.code_unit.decl 9300004 in 0 initial
        hierarchy "test.tagged_index_write.9300004"
    simulation.code_unit.decl 9300005 in 0 initial
        hierarchy "test.tagged_index_write.9300005"
    simulation.code_unit.decl 9300006 in 0 initial
        hierarchy "test.tagged_index_write.9300006"
    simulation.storage.decl 0 in 0 : !sim_fixed design hierarchy "top.fixed"
    simulation.storage.decl 1 in 0 : !sim_queue design hierarchy "top.q"
    simulation.storage.decl 2 in 0 : !sim_dyn design hierarchy "top.d"
    simulation.storage.decl 3 in 0 : i32 design hierarchy "top.j"
    simulation.storage.decl 4 in 0 : i32 design hierarchy "top.r"

    // The fixed array index is valid within [0, 1].
    // CHECK-LABEL: simulation.func @fixed_write
    // CHECK: %[[INDEX:.*]] = arith.extsi %{{.*}} : i32 to i65
    // CHECK: %[[LOW:.*]] = arith.cmpi sge, %[[INDEX]], %{{.*}} : i65
    // CHECK: %[[HIGH:.*]] = arith.cmpi sle, %[[INDEX]], %{{.*}} : i65
    // CHECK: %[[RANGE:.*]] = arith.andi %[[LOW]], %[[HIGH]] : i1
    // CHECK: %[[VALID:.*]] = arith.andi %{{.*}}, %[[RANGE]] : i1
    // CHECK: %[[ACTIVE:.*]] = simulation.union.is_active %{{.*}}[1]
    // CHECK: %[[INVALID:.*]] = arith.xori %[[VALID]], %{{.*}} : i1
    // CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[INVALID]] : i1
    // CHECK: cf.cond_br %[[PASS]]
    simulation.func @fixed_write(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %array: !simulation.ref<!sim_fixed>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64},
        %j: !simulation.ref<i32>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 3 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 9300001 : i64}> attributes {
          simulation.delay_scale = 1 : i64,
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.fixed", argument = 1,
                kind = direct, copyOut = false>,
            #simulation.argument_binding<path = "top.j", argument = 2,
                kind = direct, copyOut = false>
          ]
        } {
      talos.sv.statement.expression_statement <{node_id = 108 : i64}> {
        talos.sv.expression.assignment <{node_id = 101 : i64, assignment_kind = 0 : i32, semantic_type = !int}> {
          talos.sv.expression.member_access <{
              node_id = 102 : i64, referenced_path = "top.x",
              referenced_symbol = @x, semantic_type = !int}> attributes {
              field_ordinal = 0 : i64} {
            talos.sv.expression.member_access <{
                node_id = 103 : i64, referenced_path = "top.s",
                referenced_symbol = @s, semantic_type = !pair}> attributes {
                field_ordinal = 1 : i64} {
              talos.sv.expression.element_select <{
                  node_id = 104 : i64, semantic_type = !tagged}> {
                talos.sv.expression.named_value <{
                    node_id = 105 : i64, referenced_path = "top.fixed",
                    referenced_symbol = @fixed, semantic_type = !fixed}> {
                }
                talos.sv.expression.named_value <{
                    node_id = 106 : i64, referenced_path = "top.j",
                    referenced_symbol = @j, semantic_type = !int}> {
                }
              }
            }
          }
          talos.sv.expression.integer_literal <{
              node_id = 107 : i64, constant_value = "7",
              is_declared_unsized = true, semantic_type = !int}> {
          }
        }
      }
      simulation.return
    }

    // A queue index is valid up to the size.
    // CHECK-LABEL: simulation.func @queue_write
    // CHECK: %[[QSIZE:.*]] = simulation.container.size
    // CHECK: %[[QVALID:.*]] = arith.cmpi ule, %[[QINDEX:.*]], %[[QSIZE]] : i64
    // CHECK: %[[QACTIVE:.*]] = simulation.union.is_active %{{.*}}[1]
    // CHECK: %[[QINVALID:.*]] = arith.xori %[[QVALID]], %{{.*}} : i1
    // CHECK: %[[QPASS:.*]] = arith.ori %[[QACTIVE]], %[[QINVALID]] : i1
    // CHECK: cf.cond_br %[[QPASS]]
    simulation.func @queue_write(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %array: !simulation.ref<!sim_queue>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 1 : i64},
        %j: !simulation.ref<i32>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 3 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 9300002 : i64}> attributes {
          simulation.delay_scale = 1 : i64,
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.q", argument = 1,
                kind = direct, copyOut = false>,
            #simulation.argument_binding<path = "top.j", argument = 2,
                kind = direct, copyOut = false>
          ]
        } {
      talos.sv.statement.expression_statement <{node_id = 116 : i64}> {
        talos.sv.expression.assignment <{node_id = 109 : i64, assignment_kind = 0 : i32, semantic_type = !int}> {
          talos.sv.expression.member_access <{
              node_id = 110 : i64, referenced_path = "top.x",
              referenced_symbol = @x, semantic_type = !int}> attributes {
              field_ordinal = 0 : i64} {
            talos.sv.expression.member_access <{
                node_id = 111 : i64, referenced_path = "top.s",
                referenced_symbol = @s, semantic_type = !pair}> attributes {
                field_ordinal = 1 : i64} {
              talos.sv.expression.element_select <{
                  node_id = 112 : i64, semantic_type = !tagged}> {
                talos.sv.expression.named_value <{
                    node_id = 113 : i64, referenced_path = "top.q",
                    referenced_symbol = @q, semantic_type = !queue}> {
                }
                talos.sv.expression.named_value <{
                    node_id = 114 : i64, referenced_path = "top.j",
                    referenced_symbol = @j, semantic_type = !int}> {
                }
              }
            }
          }
          talos.sv.expression.integer_literal <{
              node_id = 115 : i64, constant_value = "7",
              is_declared_unsized = true, semantic_type = !int}> {
          }
        }
      }
      simulation.return
    }

    // A dynamic array index is valid below the size.
    // CHECK-LABEL: simulation.func @dynamic_write
    // CHECK: %[[DSIZE:.*]] = simulation.container.size
    // CHECK: %[[DVALID:.*]] = arith.cmpi ult, %[[DINDEX:.*]], %[[DSIZE]] : i64
    // CHECK: %[[DACTIVE:.*]] = simulation.union.is_active %{{.*}}[1]
    // CHECK: %[[DINVALID:.*]] = arith.xori %[[DVALID]], %{{.*}} : i1
    // CHECK: %[[DPASS:.*]] = arith.ori %[[DACTIVE]], %[[DINVALID]] : i1
    // CHECK: cf.cond_br %[[DPASS]]
    simulation.func @dynamic_write(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %array: !simulation.ref<!sim_dyn>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 2 : i64},
        %j: !simulation.ref<i32>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 3 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 9300003 : i64}> attributes {
          simulation.delay_scale = 1 : i64,
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.d", argument = 1,
                kind = direct, copyOut = false>,
            #simulation.argument_binding<path = "top.j", argument = 2,
                kind = direct, copyOut = false>
          ]
        } {
      talos.sv.statement.expression_statement <{node_id = 124 : i64}> {
        talos.sv.expression.assignment <{node_id = 117 : i64, assignment_kind = 0 : i32, semantic_type = !int}> {
          talos.sv.expression.member_access <{
              node_id = 118 : i64, referenced_path = "top.x",
              referenced_symbol = @x, semantic_type = !int}> attributes {
              field_ordinal = 0 : i64} {
            talos.sv.expression.member_access <{
                node_id = 119 : i64, referenced_path = "top.s",
                referenced_symbol = @s, semantic_type = !pair}> attributes {
                field_ordinal = 1 : i64} {
              talos.sv.expression.element_select <{
                  node_id = 120 : i64, semantic_type = !tagged}> {
                talos.sv.expression.named_value <{
                    node_id = 121 : i64, referenced_path = "top.d",
                    referenced_symbol = @d, semantic_type = !dyn}> {
                }
                talos.sv.expression.named_value <{
                    node_id = 122 : i64, referenced_path = "top.j",
                    referenced_symbol = @j, semantic_type = !int}> {
                }
              }
            }
          }
          talos.sv.expression.integer_literal <{
              node_id = 123 : i64, constant_value = "7",
              is_declared_unsized = true, semantic_type = !int}> {
          }
        }
      }
      simulation.return
    }

    // The compound assignment checks the tag of the element it reads.
    // CHECK-LABEL: simulation.func @compound_write
    // CHECK: %[[CACTIVE:.*]] = simulation.union.is_active %{{.*}}[1]
    // CHECK-NEXT: cf.cond_br %[[CACTIVE]],
    // CHECK: simulation.fatal
    simulation.func @compound_write(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %array: !simulation.ref<!sim_fixed>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64},
        %j: !simulation.ref<i32>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 3 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 9300004 : i64}> attributes {
          simulation.delay_scale = 1 : i64,
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.fixed", argument = 1,
                kind = direct, copyOut = false>,
            #simulation.argument_binding<path = "top.j", argument = 2,
                kind = direct, copyOut = false>
          ]
        } {
      talos.sv.statement.expression_statement <{node_id = 134 : i64}> {
        talos.sv.expression.assignment <{node_id = 125 : i64, assignment_kind = 0 : i32, operator_kind = 0 : i32, semantic_type = !int}> {
          talos.sv.expression.member_access <{
              node_id = 126 : i64, referenced_path = "top.x",
              referenced_symbol = @x, semantic_type = !int}> attributes {
              field_ordinal = 0 : i64} {
            talos.sv.expression.member_access <{
                node_id = 127 : i64, referenced_path = "top.s",
                referenced_symbol = @s, semantic_type = !pair}> attributes {
                field_ordinal = 1 : i64} {
              talos.sv.expression.element_select <{
                  node_id = 128 : i64, semantic_type = !tagged}> {
                talos.sv.expression.named_value <{
                    node_id = 129 : i64, referenced_path = "top.fixed",
                    referenced_symbol = @fixed, semantic_type = !fixed}> {
                }
                talos.sv.expression.named_value <{
                    node_id = 130 : i64, referenced_path = "top.j",
                    referenced_symbol = @j, semantic_type = !int}> {
                }
              }
            }
          }
          talos.sv.expression.binary_op <{
              node_id = 132 : i64, operator_kind = 0 : i32,
              semantic_type = !int}> {
            talos.sv.expression.l_value_reference <{
                node_id = 133 : i64, semantic_type = !int}> {
            }
            talos.sv.expression.integer_literal <{
                node_id = 131 : i64, constant_value = "7",
                is_declared_unsized = true, semantic_type = !int}> {
            }
          }
        }
      }
      simulation.return
    }

    // The increment in the index checks the tag of the element it reads.
    // CHECK-LABEL: simulation.func @index_increment
    // CHECK: %[[IACTIVE:.*]] = simulation.union.is_active %{{.*}}[1]
    // CHECK-NEXT: cf.cond_br %[[IACTIVE]],
    // CHECK: simulation.fatal
    simulation.func @index_increment(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %array: !simulation.ref<!sim_fixed>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64},
        %j: !simulation.ref<i32>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 3 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 9300005 : i64}> attributes {
          simulation.delay_scale = 1 : i64,
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.fixed", argument = 1,
                kind = direct, copyOut = false>,
            #simulation.argument_binding<path = "top.j", argument = 2,
                kind = direct, copyOut = false>
          ]
        } {
      talos.sv.statement.expression_statement <{node_id = 201 : i64}> {
        talos.sv.expression.assignment <{
            node_id = 202 : i64, assignment_kind = 0 : i32,
            semantic_type = !int}> {
          talos.sv.expression.member_access <{
              node_id = 203 : i64, referenced_path = "top.i",
              referenced_symbol = @i, semantic_type = !int}> attributes {
              field_ordinal = 0 : i64} {
            talos.sv.expression.element_select <{
                node_id = 204 : i64, semantic_type = !tagged}> {
              talos.sv.expression.named_value <{
                  node_id = 205 : i64, referenced_path = "top.fixed",
                  referenced_symbol = @fixed, semantic_type = !fixed}> {
              }
              talos.sv.expression.unary_op <{
                  node_id = 206 : i64, operator_kind = 12 : i32,
                  semantic_type = !int}> {
                talos.sv.expression.member_access <{
                    node_id = 207 : i64, referenced_path = "top.x",
                    referenced_symbol = @x, semantic_type = !int}> attributes {
                    field_ordinal = 0 : i64} {
                  talos.sv.expression.member_access <{
                      node_id = 208 : i64, referenced_path = "top.s",
                      referenced_symbol = @s, semantic_type = !pair}> attributes {
                      field_ordinal = 1 : i64} {
                    talos.sv.expression.element_select <{
                        node_id = 209 : i64, semantic_type = !tagged}> {
                      talos.sv.expression.named_value <{
                          node_id = 210 : i64, referenced_path = "top.fixed",
                          referenced_symbol = @fixed, semantic_type = !fixed}> {
                      }
                      talos.sv.expression.named_value <{
                          node_id = 211 : i64, referenced_path = "top.j",
                          referenced_symbol = @j, semantic_type = !int}> {
                      }
                    }
                  }
                }
              }
            }
          }
          talos.sv.expression.integer_literal <{
              node_id = 212 : i64, constant_value = "7",
              is_declared_unsized = true, semantic_type = !int}> {
          }
        }
      }
      simulation.return
    }

    // CHECK-LABEL: simulation.func @scan_write
    // CHECK: %[[SRANGE:.*]] = arith.andi %{{.*}}, %{{.*}} : i1
    // CHECK: %[[SVALID:.*]] = arith.andi %{{.*}}, %[[SRANGE]] : i1
    // CHECK: %[[SACTIVE:.*]] = simulation.union.is_active %{{.*}}[1]
    // CHECK: %[[SINVALID:.*]] = arith.xori %[[SVALID]], %{{.*}} : i1
    // CHECK: %[[SPASS:.*]] = arith.ori %[[SACTIVE]], %[[SINVALID]] : i1
    // CHECK: cf.cond_br %[[SPASS]]
    simulation.func @scan_write(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %array: !simulation.ref<!sim_fixed>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64},
        %j: !simulation.ref<i32>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 3 : i64},
        %r: !simulation.ref<i32>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 4 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 9300006 : i64}> attributes {
          simulation.delay_scale = 1 : i64,
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.fixed", argument = 1,
                kind = direct, copyOut = false>,
            #simulation.argument_binding<path = "top.j", argument = 2,
                kind = direct, copyOut = false>,
            #simulation.argument_binding<path = "top.r", argument = 3,
                kind = direct, copyOut = false>
          ]
        } {
      talos.sv.statement.expression_statement <{node_id = 301 : i64}> {
        talos.sv.expression.assignment <{
            node_id = 302 : i64, assignment_kind = 0 : i32,
            semantic_type = !int}> attributes {is_signed = true} {
          talos.sv.expression.named_value <{
              node_id = 303 : i64, referenced_path = "top.r",
              referenced_symbol = @r, semantic_type = !int}> attributes {
              is_signed = true} {
          }
          talos.sv.expression.conversion <{
              node_id = 304 : i64, semantic_type = !int}> attributes {
              is_implicit = true, is_signed = true} {
            talos.sv.expression.call <{
                argument_count = 3 : i64, callee_name = "$sscanf",
                constraint_restrictions = [],
                defaulted_arguments = array<i64: 0, 0, 0>,
                has_inline_constraints = false,
                has_iterator_expression = false,
                has_output_arguments = true, has_this_class = false,
                is_super_class = false, is_system_call = true,
                node_id = 305 : i64, semantic_type = !integer,
                subroutine_kind = 0 : i32, system_library_cell = "work.top",
                system_scope_path = "top"}> attributes {is_signed = true} {
              talos.sv.expression.string_literal <{
                  constant_value = "5", node_id = 306 : i64,
                  semantic_type = !str1}> {
              }
              talos.sv.expression.string_literal <{
                  constant_value = "%d", node_id = 307 : i64,
                  semantic_type = !str2}> {
              }
              talos.sv.expression.assignment <{
                  node_id = 308 : i64, assignment_kind = 0 : i32,
                  semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{
                    node_id = 310 : i64, referenced_path = "top.x",
                    referenced_symbol = @x, semantic_type = !int}> attributes {
                    field_ordinal = 0 : i64} {
                  talos.sv.expression.member_access <{
                      node_id = 311 : i64, referenced_path = "top.s",
                      referenced_symbol = @s, semantic_type = !pair}> attributes {
                      field_ordinal = 1 : i64} {
                    talos.sv.expression.element_select <{
                        node_id = 312 : i64, semantic_type = !tagged}> {
                      talos.sv.expression.named_value <{
                          node_id = 313 : i64, referenced_path = "top.fixed",
                          referenced_symbol = @fixed, semantic_type = !fixed}> {
                      }
                      talos.sv.expression.named_value <{
                          node_id = 314 : i64, referenced_path = "top.j",
                          referenced_symbol = @j, semantic_type = !int}> {
                      }
                    }
                  }
                }
                talos.sv.expression.empty_argument <{
                    node_id = 320 : i64, semantic_type = !int}> {
                }
              }
            }
          }
        }
      }
      simulation.return
    }

  }
}
