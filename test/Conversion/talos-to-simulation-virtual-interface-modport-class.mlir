// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The modport names an element of the interface `item`, which is no item of
// the interface (25.5.4). Each instance has its own class and structure type
// (25.9). A null check, a condition, a read of a property or of a member of a
// structure, and a trigger of an event select the instance first, and then use
// the class of that instance.
//
// interface Bus;
//   class Node; int n; struct {int m;} st; event ev; endclass
//   Node a;
//   modport mp(input .item(a));
// endinterface
// module top;
//   Bus p(), q();
//   virtual Bus.mp v;
//   int y;
//   initial begin
//     if (v.item != null) y = v.item.n;
//     if (v.item) y = v.item.st.m;
//     -> v.item.ev;
//   end
//   always @* y = v.item.n;  // waits for v only (9.4.2.2)
// endmodule
!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!vif = !talos.virtual_interface<@r::@t::@p, "mp">
!nodeP = !talos.class_handle<@r::@t::@Pb::@Pc>
!stP = !talos.source_aggregate<"top.p.Node", false, false, false, false, false, false, 0, 32, 32, 0, [{name = "m", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}]>
!nodeQ = !talos.class_handle<@r::@t::@Qb::@Qc>
!stQ = !talos.source_aggregate<"top.q.Node", false, false, false, false, false, false, 0, 32, 32, 0, [{name = "m", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}]>
!nodeB = !talos.class_handle<@r::@t::@Bb::@Bc>
!stB = !talos.source_aggregate<"top.Bus.Node", false, false, false, false, false, false, 0, 32, 32, 0, [{name = "m", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}]>
module {
  talos.sv.symbol.definition @Bus <{definition_kind = 1 : i32, hierarchical_name = "Bus", name = "Bus", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @r <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.instance @ti <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @t <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.instance @p <{hierarchical_name = "top.p", is_uninstantiated = false, name = "p", node_id = 11 : i64, referenced_path = "Bus", referenced_symbol = @Bus}> {
          talos.sv.symbol.instance_body @Pb <{hierarchical_name = "top.p", name = "Bus", node_id = 12 : i64}> attributes {virtual_interface_identity = @r::@t::@p} {
            talos.sv.type.class_type @Pc <{bitstream_width = 64 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.p.Node", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Node", node_id = 13 : i64, semantic_type = !nodeP, this_variable_path = "top.p.Node::this"}> {
              talos.sv.symbol.class_property @Pn <{hierarchical_name = "top.p.Node::n", name = "n", node_id = 14 : i64, semantic_type = !int}> {}
              talos.sv.symbol.class_property @Ps <{hierarchical_name = "top.p.Node::st", name = "st", node_id = 15 : i64, semantic_type = !stP}> {}
              talos.sv.type.unpacked_struct_type @Pu <{hierarchical_name = "top.p.Node", node_id = 16 : i64, semantic_type = !stP}> {
                talos.sv.symbol.field @Pf <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.p.Node.m", name = "m", node_id = 17 : i64, semantic_type = !int}> {}
              }
              talos.sv.symbol.class_property @Pe <{hierarchical_name = "top.p.Node::ev", name = "ev", node_id = 18 : i64, semantic_type = !talos.event}> {}
            }
            talos.sv.symbol.variable @Pa <{hierarchical_name = "top.p.a", lifetime = 1 : i32, name = "a", node_id = 19 : i64, semantic_type = !nodeP}> {}
            talos.sv.symbol.modport @Pm <{hierarchical_name = "top.p.mp", name = "mp", node_id = 20 : i64}> {
              talos.sv.symbol.modport_port @Pi <{hierarchical_name = "top.p.mp.item", name = "item", node_id = 21 : i64, semantic_type = !nodeP}> attributes {direction = 0 : i32, modport_explicit_connection} {
                talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.p.a", referenced_symbol = @r::@ti::@t::@p::@Pb::@Pa, semantic_type = !nodeP}> {}
              }
            }
          }
        }
        talos.sv.symbol.instance @q <{hierarchical_name = "top.q", is_uninstantiated = false, name = "q", node_id = 23 : i64, referenced_path = "Bus", referenced_symbol = @Bus}> {
          talos.sv.symbol.instance_body @Qb <{hierarchical_name = "top.q", name = "Bus", node_id = 24 : i64}> attributes {virtual_interface_identity = @r::@t::@p} {
            talos.sv.type.class_type @Qc <{bitstream_width = 64 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.q.Node", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Node", node_id = 25 : i64, semantic_type = !nodeQ, this_variable_path = "top.q.Node::this"}> {
              talos.sv.symbol.class_property @Qn <{hierarchical_name = "top.q.Node::n", name = "n", node_id = 26 : i64, semantic_type = !int}> {}
              talos.sv.symbol.class_property @Qs <{hierarchical_name = "top.q.Node::st", name = "st", node_id = 27 : i64, semantic_type = !stQ}> {}
              talos.sv.type.unpacked_struct_type @Qu <{hierarchical_name = "top.q.Node", node_id = 28 : i64, semantic_type = !stQ}> {
                talos.sv.symbol.field @Qf <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.q.Node.m", name = "m", node_id = 29 : i64, semantic_type = !int}> {}
              }
              talos.sv.symbol.class_property @Qe <{hierarchical_name = "top.q.Node::ev", name = "ev", node_id = 30 : i64, semantic_type = !talos.event}> {}
            }
            talos.sv.symbol.variable @Qa <{hierarchical_name = "top.q.a", lifetime = 1 : i32, name = "a", node_id = 31 : i64, semantic_type = !nodeQ}> {}
            talos.sv.symbol.modport @Qm <{hierarchical_name = "top.q.mp", name = "mp", node_id = 32 : i64}> {
              talos.sv.symbol.modport_port @Qi <{hierarchical_name = "top.q.mp.item", name = "item", node_id = 33 : i64, semantic_type = !nodeQ}> attributes {direction = 0 : i32, modport_explicit_connection} {
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.q.a", referenced_symbol = @r::@ti::@t::@q::@Qb::@Qa, semantic_type = !nodeQ}> {}
              }
            }
          }
        }
        talos.sv.symbol.instance_body @Bb <{hierarchical_name = "top.Bus", name = "Bus", node_id = 35 : i64}> attributes {is_virtual_interface_type_instance = true, virtual_interface_identity = @r::@t::@p} {
          talos.sv.type.class_type @Bc <{bitstream_width = 64 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.Bus.Node", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Node", node_id = 36 : i64, semantic_type = !nodeB, this_variable_path = "top.Bus.Node::this"}> {
            talos.sv.symbol.class_property @Bn <{hierarchical_name = "top.Bus.Node::n", name = "n", node_id = 37 : i64, semantic_type = !int}> {}
            talos.sv.symbol.class_property @Bs <{hierarchical_name = "top.Bus.Node::st", name = "st", node_id = 38 : i64, semantic_type = !stB}> {}
            talos.sv.type.unpacked_struct_type @Bu <{hierarchical_name = "top.Bus.Node", node_id = 39 : i64, semantic_type = !stB}> {
              talos.sv.symbol.field @Bf <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.Bus.Node.m", name = "m", node_id = 40 : i64, semantic_type = !int}> {}
            }
            talos.sv.symbol.class_property @Be <{hierarchical_name = "top.Bus.Node::ev", name = "ev", node_id = 41 : i64, semantic_type = !talos.event}> {}
          }
          talos.sv.symbol.variable @Ba <{hierarchical_name = "top.Bus.a", lifetime = 1 : i32, name = "a", node_id = 42 : i64, semantic_type = !nodeB}> {}
          talos.sv.symbol.modport @Bm <{hierarchical_name = "top.Bus.mp", name = "mp", node_id = 43 : i64}> {
            talos.sv.symbol.modport_port @Bi <{hierarchical_name = "top.Bus.mp.item", name = "item", node_id = 44 : i64, semantic_type = !nodeB}> attributes {direction = 0 : i32, modport_explicit_connection} {
              talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.Bus.a", referenced_symbol = @r::@ti::@t::@Bb::@Ba, semantic_type = !nodeB}> {}
            }
          }
        }
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 46 : i64, semantic_type = !vif}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 47 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @b <{hierarchical_name = "top", node_id = 48 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 49 : i64}> {
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 60 : i64}> {
              talos.sv.expression.binary_op <{node_id = 50 : i64, operator_kind = 10 : i32, semantic_type = !bit}> {
                talos.sv.expression.member_access <{node_id = 51 : i64, referenced_path = "top.Bus.mp.item", referenced_symbol = @r::@ti::@t::@Bb::@Bm::@Bi, semantic_type = !nodeB}> attributes {member_name = "item", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "mp"} {
                  talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.v", referenced_symbol = @r::@ti::@t::@v, semantic_type = !vif}> {}
                }
                talos.sv.expression.null_literal <{node_id = 53 : i64, semantic_type = !talos.null}> {}
              }
              talos.sv.statement.expression_statement <{node_id = 57 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 58 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.y", referenced_symbol = @r::@ti::@t::@y, semantic_type = !int}> {}
                  talos.sv.expression.member_access <{node_id = 54 : i64, referenced_path = "top.Bus.Node::n", referenced_symbol = @r::@ti::@t::@Bb::@Bc::@Bn, semantic_type = !int}> attributes {member_name = "n"} {
                    talos.sv.expression.member_access <{node_id = 55 : i64, referenced_path = "top.Bus.mp.item", referenced_symbol = @r::@ti::@t::@Bb::@Bm::@Bi, semantic_type = !nodeB}> attributes {member_name = "item", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "mp"} {
                      talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.v", referenced_symbol = @r::@ti::@t::@v, semantic_type = !vif}> {}
                    }
                  }
                }
              }
            }
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 70 : i64}> {
              talos.sv.expression.member_access <{node_id = 61 : i64, referenced_path = "top.Bus.mp.item", referenced_symbol = @r::@ti::@t::@Bb::@Bm::@Bi, semantic_type = !nodeB}> attributes {member_name = "item", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "mp"} {
                talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.v", referenced_symbol = @r::@ti::@t::@v, semantic_type = !vif}> {}
              }
              talos.sv.statement.expression_statement <{node_id = 67 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 68 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 69 : i64, referenced_path = "top.y", referenced_symbol = @r::@ti::@t::@y, semantic_type = !int}> {}
                  talos.sv.expression.member_access <{node_id = 63 : i64, referenced_path = "top.Bus.Node.m", referenced_symbol = @r::@ti::@t::@Bb::@Bc::@Bu::@Bf, semantic_type = !int}> attributes {field_ordinal = 0 : i64, member_name = "m", packed_offset = 0 : i64} {
                    talos.sv.expression.member_access <{node_id = 64 : i64, referenced_path = "top.Bus.Node::st", referenced_symbol = @r::@ti::@t::@Bb::@Bc::@Bs, semantic_type = !stB}> attributes {member_name = "st"} {
                      talos.sv.expression.member_access <{node_id = 65 : i64, referenced_path = "top.Bus.mp.item", referenced_symbol = @r::@ti::@t::@Bb::@Bm::@Bi, semantic_type = !nodeB}> attributes {member_name = "item", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "mp"} {
                        talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "top.v", referenced_symbol = @r::@ti::@t::@v, semantic_type = !vif}> {}
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.event_trigger <{has_timing_control = false, is_nonblocking = false, node_id = 71 : i64}> {
              talos.sv.expression.member_access <{node_id = 72 : i64, referenced_path = "top.Bus.Node::ev", referenced_symbol = @r::@ti::@t::@Bb::@Bc::@Be, semantic_type = !talos.event}> attributes {member_name = "ev"} {
                talos.sv.expression.member_access <{node_id = 73 : i64, referenced_path = "top.Bus.mp.item", referenced_symbol = @r::@ti::@t::@Bb::@Bm::@Bi, semantic_type = !nodeB}> attributes {member_name = "item", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "mp"} {
                  talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "top.v", referenced_symbol = @r::@ti::@t::@v, semantic_type = !vif}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @w <{hierarchical_name = "top", node_id = 75 : i64, procedure_kind = 2 : i32}> {
          talos.sv.statement.timed <{node_id = 76 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 77 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 81 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 82 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "top.y", referenced_symbol = @r::@ti::@t::@y, semantic_type = !int}> {}
                talos.sv.expression.member_access <{node_id = 78 : i64, referenced_path = "top.Bus.Node::n", referenced_symbol = @r::@ti::@t::@Bb::@Bc::@Bn, semantic_type = !int}> attributes {member_name = "n"} {
                  talos.sv.expression.member_access <{node_id = 79 : i64, referenced_path = "top.Bus.mp.item", referenced_symbol = @r::@ti::@t::@Bb::@Bm::@Bi, semantic_type = !nodeB}> attributes {member_name = "item", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "mp"} {
                    talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "top.v", referenced_symbol = @r::@ti::@t::@v, semantic_type = !vif}> {}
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

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[IDP:.*]] = simulation.class.id %{{.*}} : !simulation.class_handle<@__talos_class_Pc>
// CHECK: %[[NULLP:.*]] = simulation.class.id %{{.*}} : !simulation.class_handle<@__talos_class_Pc>
// CHECK: arith.cmpi ne, %[[IDP]], %[[NULLP]] : i64
// CHECK: %[[IDQ:.*]] = simulation.class.id %{{.*}} : !simulation.class_handle<@__talos_class_Qc>
// CHECK: %[[NULLQ:.*]] = simulation.class.id %{{.*}} : !simulation.class_handle<@__talos_class_Qc>
// CHECK: arith.cmpi ne, %[[IDQ]], %[[NULLQ]] : i64
// CHECK: simulation.class.field_ref %{{.*}}[@__talos_class_Pc_field_0] : !simulation.class_handle<@__talos_class_Pc> -> !simulation.managed_ref<i32,
// CHECK: simulation.class.field_ref %{{.*}}[@__talos_class_Qc_field_0] : !simulation.class_handle<@__talos_class_Qc> -> !simulation.managed_ref<i32,
// CHECK: simulation.class.id %{{.*}} : !simulation.class_handle<@__talos_class_Pc>
// CHECK: arith.cmpi ne,
// CHECK: simulation.class.id %{{.*}} : !simulation.class_handle<@__talos_class_Qc>
// CHECK: arith.cmpi ne,
// CHECK: simulation.class.field_ref %{{.*}}[@__talos_class_Pc_field_1] : !simulation.class_handle<@__talos_class_Pc>
// CHECK: simulation.class.field_ref %{{.*}}[@__talos_class_Qc_field_1] : !simulation.class_handle<@__talos_class_Qc>
// CHECK: simulation.class.field_ref %{{.*}}[@__talos_class_Pc_field_2] : !simulation.class_handle<@__talos_class_Pc> -> !simulation.managed_ref<!simulation.event,
// CHECK: simulation.class.field_ref %{{.*}}[@__talos_class_Qc_field_2] : !simulation.class_handle<@__talos_class_Qc> -> !simulation.managed_ref<!simulation.event,

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[V:arg[0-9]+]]: !simulation.ref<!simulation.virtual_interface
// CHECK-NOT: simulation.suspend.any
// CHECK: simulation.suspend.change %[[V]] to
// CHECK-SAME: schedule.top_level_wildcard_wait
