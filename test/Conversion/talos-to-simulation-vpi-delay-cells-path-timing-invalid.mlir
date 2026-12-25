// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' -verify-diagnostics -o /dev/null

// IEEE 1800-2023 38.32: the actor of a gate whose delays VPI may write reads
// them from its delay cells. A path plan (here the state-dependent path
// `if (b) (a => y) = 3` on `buf g(y, a)`) schedules with the path's delays and
// would never read the cells, so lowering rejects the pair rather than
// silently ignoring the cells. Preparation never makes such a gate writable;
// this input is prepared IR with the gate's anchor, actor declaration and
// actor marked writable by hand.
#loc = loc("p.sv":2:1)
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> attributes {declared_time_precision_fs = 1000000 : i64} {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_anchor = @__talos_vpi_anchor_0, simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_anchor = @__talos_vpi_anchor_1, simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.port @s5.a <{direction = 0 : i32, hierarchical_name = "top.a", name = "a", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s6.a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s7.b <{direction = 0 : i32, hierarchical_name = "top.b", name = "b", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s8.b <{hierarchical_name = "top.b", is_implicit = false, name = "b", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s9.y <{direction = 1 : i32, hierarchical_name = "top.y", name = "y", node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s10.y <{hierarchical_name = "top.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.primitive_instance @s11.g <{hierarchical_name = "top.g", name = "g", node_id = 11 : i64}> attributes {primitive_name = "buf", simulation.vpi_anchor = @__talos_vpi_anchor_2, talos.timing_path_rules = [#simulation.timing_path_rule<inputs = ["top.a"], snapshots = ["top.y.$timing_path_snapshot_13_0"], polarity = 0, delays = [3000000], pulseReject = [3000000], pulseError = [3000000], selection = <inputLows = [0], inputWidths = [1], inputLsbs = [0], outputLow = 0, outputWidth = 1, outputRootWidth = 1, driverNode = 13>, condition = <kind = if, group = 0, node = 18, evaluator = @observer_17_18, captures = ["top.b"]>>], time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_primitive_delay_banks_fs = array<i64: 1, 0, 0, 0>, vpi_primitive_delay_fs = array<i64: 0>, vpi_primitive_delay_phase = 1 : i32, vpi_primitive_enable_delay_writes} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
            talos.sv.expression.empty_argument <{node_id = 14 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.specify_block @s12 <{hierarchical_name = "top", node_id = 16 : i64}> {
          talos.sv.symbol.timing_path @s13 <{hierarchical_name = "top", node_id = 17 : i64}> attributes {simulation.vpi_anchor = @__talos_vpi_timing_5, talos.simple_timing_path, timing_condition, timing_connection_full = false, timing_delay_count = 1 : i64, timing_delay_fs = array<i64: 3000000>, timing_delay_invariant, timing_edge_identifier = 0 : i32, timing_edge_polarity = 0 : i32, timing_input_count = 1 : i64, timing_input_path = "top.a", timing_input_paths = ["top.a"], timing_input_terminals = [{low = 0 : i64, lsb = 0 : i64, path = "top.a", root_width = 1 : i64, width = 1 : i64}], timing_input_widths = array<i64: 1>, timing_output_count = 1 : i64, timing_output_path = "top.y", timing_output_terminal = {low = 0 : i64, lsb = 0 : i64, path = "top.y", root_width = 1 : i64, width = 1 : i64}, timing_output_width = 1 : i64, timing_polarity = 0 : i32, timing_source_delay_count = 1 : i64, timing_source_terminals, timing_state_dependent = true, vpi_path_timing = #simulation.vpi_path_timing<delays = [3], delayInvariant = true, pulseInvariant = true>} {
            talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false, simulation.observer = @observer_17_18, simulation.observer_captures = ["top.b"], simulation.observer_dependencies = ["top.b"], simulation.observer_result = 2 : i32, talos.timing_path_condition_truth} {
            }
            talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
            talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
            talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 21 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
            }
          }
        }
      }
    }
  }
  simulation.design @design <{time_precision_fs = 1000000 : i64}> {
    simulation.scope.decl 0 hierarchy "\\$root " debug "$root" {dpi_precision_femtoseconds = 1000000 : i64, dpi_unit_femtoseconds = 1000000 : i64}
    simulation.vpi_definition.decl @__talos_vpi_definition_0 type 32 name "top" definition_loc #loc <{default_net_type = 1 : i32, unconnected_drive = 1 : i32}>
    simulation.scope.decl 1 parent 0 hierarchy "top" debug "top" source_definition "top" vpi_kind 32 definition @__talos_vpi_definition_0 specialization @__talos_vpi_definition_specialization_0 {dpi_precision_femtoseconds = 1000000 : i64, dpi_unit_femtoseconds = 1000000 : i64}
    simulation.vpi_object.anchor @__talos_vpi_anchor_0 id 0 type 600 in 0 ordinal 0 hierarchy "$unit" debug "" <{is_compilation_unit}> {definition_loc = #loc, vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 9 : i32, value = "$unit">, #simulation.vpi_property<selector = 11 : i32, value = -9 : i32>, #simulation.vpi_property<selector = 12 : i32, value = -9 : i32>, #simulation.vpi_property<selector = 600 : i32, value = true>, #simulation.vpi_property<selector = 602 : i32, value = true>]>}
    simulation.vpi_object.anchor @__talos_vpi_anchor_1 id 1 type 32 in 1 ordinal 1 hierarchy "top" debug "top" <{backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>}> {vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 7 : i32, value = true>, #simulation.vpi_property<selector = 9 : i32, value = "top">, #simulation.vpi_property<selector = 600 : i32, value = true>]>}
    simulation.vpi_object.anchor @__talos_vpi_anchor_2 id 2 type 21 in 1 parent @__talos_vpi_anchor_1 ordinal 0 hierarchy "top.g" debug "g" <{primitive_input_count = 1 : i64}> {simulation.vpi_delay_cells = array<i64: 1, 2, 3>, simulation.vpi_primitive_delay_code_unit = 3223533434343634822 : i64, simulation.vpi_primitive_delay_write_policy = 12288 : i32, simulation.vpi_primitive_delays = array<i64: 0>, simulation.vpi_primitive_delay_corners = array<i64: 1, 0, 0, 0>}
    simulation.vpi_definition.decl @__talos_vpi_primitive_definition_7 type 21 name "buf" primitive_type 7
    simulation.vpi_definition.bind @__talos_vpi_anchor_2 to @__talos_vpi_primitive_definition_7
    simulation.vpi_definition_member.decl @__talos_vpi_definition_member_0 of @__talos_vpi_definition_0 type 28 ordinal 0 name "a" direction input 
    simulation.vpi_definition_member.decl @__talos_vpi_definition_member_1 of @__talos_vpi_definition_0 type 28 ordinal 1 name "b" direction input 
    simulation.vpi_definition_member.decl @__talos_vpi_definition_member_2 of @__talos_vpi_definition_0 type 28 ordinal 2 name "y" direction output 
    simulation.vpi_definition_specialization.decl @__talos_vpi_definition_specialization_0 of @__talos_vpi_definition_0
    simulation.vpi_definition_member.specialize @__talos_vpi_definition_specialization_0 member @__talos_vpi_definition_member_0 type <kind = logic, isSigned = false, isFourState = true, range = [0, 0], children = [], childNames = []> 
    simulation.vpi_definition_member.specialize @__talos_vpi_definition_specialization_0 member @__talos_vpi_definition_member_1 type <kind = logic, isSigned = false, isFourState = true, range = [0, 0], children = [], childNames = []> 
    simulation.vpi_definition_member.specialize @__talos_vpi_definition_specialization_0 member @__talos_vpi_definition_member_2 type <kind = logic, isSigned = false, isFourState = true, range = [0, 0], children = [], childNames = []> 
    simulation.net.decl 0 in 1 : !simulation.logic<1> design hierarchy "top.a" debug "a" <{vpi_type = #simulation.vpi_type<kind = logic, isSigned = false, isFourState = true, range = [0, 0], children = [], childNames = []>}> {coverage.source_authored, vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 22 : i32, value = 1 : i32>, #simulation.vpi_property<selector = 27 : i32, value = 0 : i32>]>}
    simulation.net.decl 1 in 1 : !simulation.logic<1> design hierarchy "top.b" debug "b" <{vpi_type = #simulation.vpi_type<kind = logic, isSigned = false, isFourState = true, range = [0, 0], children = [], childNames = []>}> {coverage.source_authored, vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 22 : i32, value = 1 : i32>, #simulation.vpi_property<selector = 27 : i32, value = 0 : i32>]>}
    simulation.net.decl 2 in 1 : !simulation.logic<1> design hierarchy "top.y" debug "y" <{vpi_type = #simulation.vpi_type<kind = logic, isSigned = false, isFourState = true, range = [0, 0], children = [], childNames = []>}> {coverage.source_authored, vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 22 : i32, value = 1 : i32>, #simulation.vpi_property<selector = 27 : i32, value = 0 : i32>]>}
    simulation.vpi_object.anchor @__talos_vpi_terminal_3 id 3 type 46 in 1 parent @__talos_vpi_anchor_2 ordinal 0 hierarchy "" debug ""  {vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 20 : i32, value = 2 : i32>]>}
    simulation.vpi_relation.decl <kind = symbol, symbol = @__talos_vpi_terminal_3> selector 102 handle ordinal 0 to <kind = net, id = 2 : i64>
    simulation.vpi_object.anchor @__talos_vpi_terminal_4 id 4 type 46 in 1 parent @__talos_vpi_anchor_2 ordinal 1 hierarchy "" debug ""  {vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 20 : i32, value = 1 : i32>]>}
    simulation.vpi_relation.decl <kind = symbol, symbol = @__talos_vpi_terminal_4> selector 102 handle ordinal 0 to <kind = net, id = 0 : i64>
    simulation.vpi_relation.decl <kind = net, id = 0 : i64> selector 46 iterate ordinal 0 to <kind = symbol, symbol = @__talos_vpi_terminal_4>
    simulation.vpi_relation.decl <kind = net, id = 0 : i64> selector 93 iterate ordinal 0 to <kind = symbol, symbol = @__talos_vpi_terminal_4>
    simulation.vpi_relation.decl <kind = net, id = 0 : i64> selector 101 iterate ordinal 0 to <kind = symbol, symbol = @__talos_vpi_terminal_4>
    simulation.vpi_relation.decl <kind = net, id = 0 : i64> selector 123 iterate ordinal 0 to <kind = symbol, symbol = @__talos_vpi_terminal_4>
    simulation.vpi_relation.decl <kind = net, id = 2 : i64> selector 46 iterate ordinal 0 to <kind = symbol, symbol = @__talos_vpi_terminal_3>
    simulation.vpi_relation.decl <kind = net, id = 2 : i64> selector 91 iterate ordinal 0 to <kind = symbol, symbol = @__talos_vpi_terminal_3>
    simulation.vpi_relation.decl <kind = net, id = 2 : i64> selector 101 iterate ordinal 0 to <kind = symbol, symbol = @__talos_vpi_terminal_3>
    simulation.vpi_relation.decl <kind = net, id = 2 : i64> selector 122 iterate ordinal 0 to <kind = symbol, symbol = @__talos_vpi_terminal_3>
    simulation.driver.decl 0 in 1 drives 2 : !simulation.logic<1> design hierarchy "top.y" debug "continuous" <{driven_low = 0 : i64, driven_width = 1 : i64}>
    simulation.vpi_terminal_driver.bind @__talos_vpi_terminal_3 low 0 bit 0
    simulation.storage.decl 0 in 1 : !simulation.logic<1> design hierarchy "top.y.$timing_path_snapshot_13_0" debug "__talos_timing_path_snapshot" 
    simulation.storage.decl 1 in 1 : i64 design hierarchy "__talos_vpi_anchor_2.$vpi_delay_cell_0" debug "__talos_vpi_delay_cell" {simulation.initial_value = 0 : i64}
    simulation.storage.decl 2 in 1 : i64 design hierarchy "__talos_vpi_anchor_2.$vpi_delay_cell_1" debug "__talos_vpi_delay_cell" {simulation.initial_value = 0 : i64}
    simulation.storage.decl 3 in 1 : i64 design hierarchy "__talos_vpi_anchor_2.$vpi_delay_cell_2" debug "__talos_vpi_delay_cell" {simulation.initial_value = 0 : i64}
    simulation.code_unit.decl 5638634834640475171 in 0 root_initializer hierarchy "__talos_root" debug "root initializer" <{internal}>
    simulation.code_unit.decl 3223533434343634822 in 1 continuous hierarchy "top.g.$code_unit_11" debug "g" <{internal}> {simulation.vpi_primitive_delay_source = @__talos_vpi_anchor_2}
    simulation.code_unit.decl 1466094947392573328 in 1 observer hierarchy "top.$timing_path.17.$observer.18.specify_condition" debug "" <{internal}>
    simulation.func @__talos_root(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 5638634834640475171 : i64, domain = 0 : i32, entry_kind = 0 : i32, home_region = 2 : i32}> {
      %0 = simulation.context.net %arg0[0] : !simulation.net<!simulation.logic<1>>
      %1 = simulation.context.net %arg0[2] : !simulation.net<!simulation.logic<1>>
      %2 = simulation.context.storage %arg0[0] : !simulation.ref<!simulation.logic<1>>
      %3 = simulation.context.net %arg0[1] : !simulation.net<!simulation.logic<1>>
      %4 = simulation.context.driver %arg0[0] : !simulation.driver<!simulation.logic<1>>
      %5 = simulation.random.initialization_enter %arg0 <{scope = 3 : i64}> : (!simulation.context) -> i64
      %6 = simulation.spawn @unit_0(%arg0, %0, %1, %2, %3, %4)  : !simulation.context, !simulation.net<!simulation.logic<1>>, !simulation.net<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>>, !simulation.net<!simulation.logic<1>>, !simulation.driver<!simulation.logic<1>> -> !simulation.process
      simulation.random.initialization_leave %arg0, %5  : (!simulation.context, i64) -> ()
      simulation.return
    }
    simulation.vpi_object.anchor @__talos_vpi_timing_5 id 5 type 31 in 1 parent @__talos_vpi_anchor_1 ordinal 1 hierarchy "" debug ""  {vpi_path_timing = #simulation.vpi_path_timing<delays = [3], delayInvariant = true, pulseInvariant = true>, vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 34 : i32, value = 3 : i32>, #simulation.vpi_property<selector = 35 : i32, value = 3 : i32>, #simulation.vpi_property<selector = 37 : i32, value = 2 : i32>, #simulation.vpi_property<selector = 71 : i32, value = false>]>}
    simulation.vpi_expression.decl @__talos_vpi_rtl_expression_0 id 0 type 7 in 1 owned_by <kind = symbol, symbol = @__talos_vpi_timing_5> selector 72 handle ordinal 0 : i32 <{immutable_value = #simulation.frozen_constant<value = [3 : i32, 0 : i32], isSigned = true> : i32, vpi_type = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @__talos_vpi_timing_5> selector 72 handle ordinal 0 to <kind = symbol, symbol = @__talos_vpi_rtl_expression_0>
    simulation.vpi_relation.decl <kind = symbol, symbol = @__talos_vpi_timing_5> selector 71 handle ordinal 0 to <kind = net, id = 1 : i64>
    simulation.vpi_object.anchor @__talos_vpi_timing_6 id 6 type 43 in 1 parent @__talos_vpi_timing_5 ordinal 0 hierarchy "" debug ""  {vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 20 : i32, value = 1 : i32>, #simulation.vpi_property<selector = 36 : i32, value = 0 : i32>]>}
    simulation.vpi_relation.decl <kind = symbol, symbol = @__talos_vpi_timing_5> selector 95 iterate ordinal 0 to <kind = symbol, symbol = @__talos_vpi_timing_6>
    simulation.vpi_relation.decl <kind = symbol, symbol = @__talos_vpi_timing_6> selector 31 handle ordinal 0 to <kind = symbol, symbol = @__talos_vpi_timing_5>
    simulation.vpi_relation.decl <kind = symbol, symbol = @__talos_vpi_timing_6> selector 102 handle ordinal 0 to <kind = net, id = 0 : i64>
    simulation.vpi_relation.decl <kind = net, id = 0 : i64> selector 43 iterate ordinal 0 to <kind = symbol, symbol = @__talos_vpi_timing_6>
    simulation.vpi_object.anchor @__talos_vpi_timing_7 id 7 type 43 in 1 parent @__talos_vpi_timing_5 ordinal 1 hierarchy "" debug ""  {vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 20 : i32, value = 2 : i32>, #simulation.vpi_property<selector = 36 : i32, value = 0 : i32>]>}
    simulation.vpi_relation.decl <kind = symbol, symbol = @__talos_vpi_timing_5> selector 96 iterate ordinal 0 to <kind = symbol, symbol = @__talos_vpi_timing_7>
    simulation.vpi_relation.decl <kind = symbol, symbol = @__talos_vpi_timing_7> selector 31 handle ordinal 0 to <kind = symbol, symbol = @__talos_vpi_timing_5>
    simulation.vpi_relation.decl <kind = symbol, symbol = @__talos_vpi_timing_7> selector 102 handle ordinal 0 to <kind = net, id = 2 : i64>
    simulation.vpi_relation.decl <kind = net, id = 2 : i64> selector 43 iterate ordinal 0 to <kind = symbol, symbol = @__talos_vpi_timing_7>
    // expected-error @below {{VPI-writable primitive delays cannot follow path timing}}
    simulation.func private @unit_0(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !simulation.net<!simulation.logic<1>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %arg2: !simulation.net<!simulation.logic<1>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 2 : i64}, %arg3: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %arg4: !simulation.net<!simulation.logic<1>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 1 : i64}, %arg5: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 3223533434343634822 : i64, domain = 0 : i32, entry_kind = 7 : i32, home_region = 2 : i32}> attributes {schedule.primitive_name = "buf", simulation.vpi_delay_cells = array<i64: 1, 2, 3>, simulation.bindings = [#simulation.argument_binding<path = "top.a", argument = 1, kind = direct, copyOut = false>, #simulation.argument_binding<path = "top.y", argument = 2, kind = direct, copyOut = false>, #simulation.argument_binding<path = "top.y.$timing_path_snapshot_13_0", argument = 3, kind = direct, copyOut = false>, #simulation.argument_binding<path = "top.b", argument = 4, kind = direct, copyOut = false>, #simulation.argument_binding<path = "top.y", argument = 5, kind = lvalue_only, copyOut = false, lvalueNode = 13 : i64>], simulation.delay_quantum = 1 : i64, simulation.delay_scale = 1 : i64, simulation.hierarchical_name = "top.g", simulation.timing_path_rules = [#simulation.timing_path_rule<inputs = ["top.a"], snapshots = ["top.y.$timing_path_snapshot_13_0"], polarity = 0, delays = [3], pulseReject = [3], pulseError = [3], selection = <inputLows = [0], inputWidths = [1], inputLsbs = [0], outputLow = 0, outputWidth = 1, outputRootWidth = 1, driverNode = 13>, condition = <kind = if, group = 0, node = 18, evaluator = @observer_17_18, captures = ["top.b"]>>]} {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
        talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
        }
        talos.sv.expression.empty_argument <{node_id = 14 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
        }
      }
      talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
      }
      simulation.return
    }
    simulation.func private @observer_17_18(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !simulation.net<!simulation.logic<1>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{code_unit_id = 1466094947392573328 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> attributes {schedule.observer_four_state = false, schedule.observer_width = 1 : i32, simulation.bindings = [#simulation.argument_binding<path = "top.b", argument = 1, kind = direct, copyOut = false>], simulation.delay_quantum = 1 : i64, simulation.delay_scale = 1 : i64, simulation.observer_result = 2 : i32} {
      talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false, simulation.observer = @observer_17_18, simulation.observer_captures = ["top.b"], simulation.observer_dependencies = ["top.b"], simulation.observer_result = 2 : i32, talos.timing_path_condition_truth} {
      }
      %0 = builtin.unrealized_conversion_cast to i1 {simulation.placeholder}
      simulation.return %0 : i1
    }
  }
}

