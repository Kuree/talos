#logic = #simulation.vpi_type<kind = logic, isSigned = false,
    isFourState = true, range = [0, 0], children = [], childNames = []>
#vector = #simulation.vpi_type<kind = logic, isSigned = false,
    isFourState = true, range = [3, 0], children = [], childNames = []>
#words = #simulation.vpi_type<kind = unpacked_array, isSigned = false,
    isFourState = true, range = [1, 0], children = [#vector], childNames = []>
#row = #simulation.vpi_type<kind = unpacked_array, isSigned = false,
    isFourState = true, range = [4, 3], children = [#vector], childNames = []>
#grid = #simulation.vpi_type<kind = unpacked_array, isSigned = false,
    isFourState = true, range = [-1, 0], children = [#row], childNames = []>
#real = #simulation.vpi_type<kind = real, isSigned = false,
    isFourState = false, range = [], children = [], childNames = []>
#datum = #simulation.vpi_type<kind = unpacked_array, isSigned = false,
    isFourState = false, range = [0, 2], children = [#real], childNames = []>
#nettype_array = #simulation.vpi_type<kind = unpacked_array, isSigned = false,
    isFourState = false, range = [3, 2], children = [#datum], childNames = []>
#nettype_grid = #simulation.vpi_type<kind = unpacked_array, isSigned = false,
    isFourState = false, range = [-1, 0], children = [#nettype_array], childNames = []>
#nettype_net = #simulation.vpi_properties<[
  #simulation.vpi_property<selector = 22 : i32, value = 14 : i32>]>
#index = #simulation.vpi_type<kind = int, isSigned = true,
    isFourState = false, range = [31, 0], children = [], childNames = []>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @static_arrays {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" {vpi_kind = 32 : i32}
    simulation.scope.decl 2 parent 1 hierarchy "top.m[1][-1]" {vpi_kind = 32 : i32}
    simulation.scope.decl 3 parent 1 hierarchy "top.m[1][0]" {vpi_kind = 32 : i32}
    simulation.scope.decl 4 parent 1 hierarchy "top.m[0][-1]" {vpi_kind = 32 : i32}
    simulation.scope.decl 5 parent 1 hierarchy "top.m[0][0]" {vpi_kind = 32 : i32}
    simulation.scope.decl 6 parent 1 hierarchy "top.i[2]" {vpi_kind = 601 : i32}
    simulation.scope.decl 7 parent 1 hierarchy "top.p[-2]" {vpi_kind = 602 : i32}
    simulation.scope.decl 8 parent 1 hierarchy "top.generated[-3].child" {vpi_kind = 32 : i32}
    simulation.scope.decl 9 parent 1 hierarchy "top.conditional.child" {vpi_kind = 32 : i32}
    simulation.scope.decl 10 parent 0 hierarchy "standalone" {vpi_kind = 602 : i32}
    simulation.scope.decl 11 parent 1 hierarchy "top.generated[-3].workers[0]" {vpi_kind = 32 : i32}
    simulation.scope.decl 12 parent 1 hierarchy "top.generated[-3].workers[1]" {vpi_kind = 32 : i32}
    simulation.scope.decl 13 parent 1 hierarchy "top.conditional.ifc" {vpi_kind = 601 : i32}
    simulation.scope.decl 14 parent 1 hierarchy "top.conditional.prog" {vpi_kind = 602 : i32}

    simulation.net.decl 0 in 6 : !simulation.logic<4> design
        hierarchy "top.i[2].bus" <{vpi_type = #vector}> loc("netref.sv":21:5)
    simulation.net.decl 1 in 6 : !simulation.unpacked_array<1 : 0 x !simulation.logic<4>> design
        hierarchy "top.i[2].words" <{vpi_type = #words}>
    simulation.net.decl 2 in 10 : !simulation.logic<1> design
        hierarchy "standalone.net" <{vpi_type = #logic}>
    simulation.net.decl 3 in 6
        : !simulation.unpacked_array<-1 : 0 x !simulation.unpacked_array<4 : 3 x !simulation.logic<4>>> design
        hierarchy "top.i[2].grid" <{vpi_type = #grid}>
    simulation.vpi_nettype.decl @atomic_type id 0 in 1 owner @top
        hierarchy "top.atomic_type" debug "atomic_type" <{target_type = #datum}>
    simulation.net.decl 4 in 1 : !simulation.unpacked_array<0 : 2 x f64> design
        hierarchy "top.atomic_net" <{nettype = @atomic_type, vpi_type = #datum}>
        {vpi_properties = #nettype_net}
    simulation.net.decl 5 in 1
        : !simulation.unpacked_array<3 : 2 x !simulation.unpacked_array<0 : 2 x f64>> design
        hierarchy "top.atomic_nets" <{nettype = @atomic_type, vpi_type = #nettype_array}>
        {vpi_properties = #nettype_net}
    simulation.net.decl 6 in 1
        : !simulation.unpacked_array<-1 : 0 x !simulation.unpacked_array<3 : 2 x !simulation.unpacked_array<0 : 2 x f64>>> design
        hierarchy "top.atomic_grid" <{nettype = @atomic_type, vpi_type = #nettype_grid}>
        {vpi_properties = #nettype_net}
    simulation.net.decl 7 in 1 : !simulation.logic<1> design
        hierarchy "top.implicit" <{vpi_type = #logic}>
        {vpi_properties = #simulation.vpi_properties<[
          #simulation.vpi_property<selector = 26 : i32, value = true>]>}
        loc("netref.sv":37:9)
    simulation.net.decl 8 in 1 : !simulation.logic<4> design
        hierarchy "top.generated[-3].net" <{vpi_type = #vector}>
    simulation.net.decl 9 in 1 : !simulation.unpacked_array<1 : 0 x !simulation.logic<4>> design
        hierarchy "top.generated[-3].nets" <{vpi_type = #words}>
    simulation.vpi_net_identity.decl 0 backed_by 7 in 1 : !simulation.logic<1>
        hierarchy "top.generated[-3].alias_net" debug "alias_net" <{vpi_type = #logic}>
    simulation.vpi_relation.decl <kind = net_identity, id = 0 : i64>
        selector 126 handle ordinal 0 to <kind = net, id = 7 : i64>
    simulation.net.decl 10 in 1 : !simulation.logic<1> design
        hierarchy "top.generated[-3].link" <{vpi_type = #logic}>
        {vpi_properties = #simulation.vpi_properties<[
          #simulation.vpi_property<selector = 22 : i32, value = 16 : i32>]>}
    simulation.vpi_object.anchor @generated_interconnect id 42 type 533 in 1
        parent @generated_n3 ordinal 4 hierarchy "top.generated[-3].link" debug "link" <{
      backing = #simulation.vpi_backing<kind = net, id = 10 : i64>
    }>
    simulation.net.decl 11 in 1 : !simulation.unpacked_array<0 : 2 x f64> design
        hierarchy "top.generated[-3].atomic" <{nettype = @atomic_type, vpi_type = #datum}>
        {vpi_properties = #nettype_net}
    simulation.net.decl 12 in 1
        : !simulation.unpacked_array<3 : 2 x !simulation.unpacked_array<0 : 2 x f64>> design
        hierarchy "top.generated[-3].bank" <{nettype = @atomic_type, vpi_type = #nettype_array}>
        {vpi_properties = #nettype_net}
    simulation.vpi_relation.decl <kind = symbol, symbol = @generated_n3>
        selector 36 iterate ordinal 0 to <kind = net, id = 8 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @generated_n3>
        selector 36 iterate ordinal 1 to <kind = net_identity, id = 0 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @generated_n3>
        selector 36 iterate ordinal 2 to <kind = net, id = 11 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @generated_n3>
        selector 114 iterate ordinal 0 to <kind = net, id = 9 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @generated_n3>
        selector 114 iterate ordinal 1 to <kind = net, id = 12 : i64>

    simulation.statement.decl 1 scope 1 type 8
    simulation.vpi_statement_relation.decl scope 1 type 32 selector 8 ordinal 0 modes 2 to 1
    simulation.vpi_expression.decl @bus_bit id 0 type 37 in 1
        owned_by <kind = statement, id = 1 : i64> selector 82 handle ordinal 0
        : !simulation.logic<1> <{vpi_type = #logic}>
    simulation.vpi_expression.decl @bit_index id 1 type 7 in 1
        owned_by <kind = symbol, symbol = @bus_bit> selector 78 handle ordinal 0
        : i32 <{vpi_type = #index,
          immutable_value = #simulation.frozen_constant<value = [2 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl <kind = statement, id = 1 : i64>
        selector 82 handle ordinal 0 to <kind = symbol, symbol = @bus_bit>
    simulation.vpi_relation.decl <kind = symbol, symbol = @bus_bit>
        selector 81 handle ordinal 0 to <kind = net, id = 0 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @bus_bit>
        selector 78 handle ordinal 0 to <kind = symbol, symbol = @bit_index>

    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0
        hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @modules id 1 type 112 in 1 parent @top
        ordinal 0 hierarchy "top.m" debug "m" <{
      index_ranges = array<i64: 1, 0, -1, 0>
    }>
    simulation.vpi_object.anchor @m_1_n1 id 2 type 32 in 2 parent @modules
        ordinal 0 hierarchy "top.m[1][-1]" debug "m[1][-1]" <{
      backing = #simulation.vpi_backing<kind = scope, id = 2 : i64>,
      member_indices = array<i64: 1, -1>
    }>
    simulation.vpi_object.anchor @m_1_0 id 3 type 32 in 3 parent @modules
        ordinal 1 hierarchy "top.m[1][0]" debug "m[1][0]" <{
      backing = #simulation.vpi_backing<kind = scope, id = 3 : i64>,
      member_indices = array<i64: 1, 0>
    }>
    simulation.vpi_object.anchor @m_0_n1 id 4 type 32 in 4 parent @modules
        ordinal 2 hierarchy "top.m[0][-1]" debug "m[0][-1]" <{
      backing = #simulation.vpi_backing<kind = scope, id = 4 : i64>,
      member_indices = array<i64: 0, -1>
    }>
    simulation.vpi_object.anchor @m_0_0 id 5 type 32 in 5 parent @modules
        ordinal 3 hierarchy "top.m[0][0]" debug "m[0][0]" <{
      backing = #simulation.vpi_backing<kind = scope, id = 5 : i64>,
      member_indices = array<i64: 0, 0>
    }>
    simulation.vpi_object.anchor @interfaces id 6 type 603 in 1 parent @top
        ordinal 1 hierarchy "top.i" debug "i" <{
      index_ranges = array<i64: 2, 2>
    }>
    simulation.vpi_object.anchor @i_2 id 7 type 601 in 6 parent @interfaces
        ordinal 0 hierarchy "top.i[2]" debug "i[2]" <{
      backing = #simulation.vpi_backing<kind = scope, id = 6 : i64>,
      member_indices = array<i64: 2>
    }>
    simulation.vpi_object.anchor @programs id 8 type 604 in 1 parent @top
        ordinal 2 hierarchy "top.p" debug "p" <{
      index_ranges = array<i64: -2, -2>
    }>
    simulation.vpi_object.anchor @p_n2 id 9 type 602 in 7 parent @programs
        ordinal 0 hierarchy "top.p[-2]" debug "p[-2]" <{
      backing = #simulation.vpi_backing<kind = scope, id = 7 : i64>,
      member_indices = array<i64: -2>
    }>

    simulation.vpi_object.anchor @gate id 10 type 21 in 1 parent @top
        ordinal 3 hierarchy "top.gate" debug "gate" <{
      primitive_input_count = 2 : i64
    }>
    simulation.vpi_object.anchor @gates id 11 type 111 in 1 parent @top
        ordinal 4 hierarchy "top.ga" debug "ga" <{
      index_ranges = array<i64: 3, 3>
    }>
    simulation.vpi_object.anchor @gate_3 id 12 type 21 in 1 parent @gates
        ordinal 0 hierarchy "top.ga[3]" debug "ga[3]" <{
      member_indices = array<i64: 3>, primitive_input_count = 1 : i64
    }>
    simulation.vpi_object.anchor @switch id 13 type 55 in 1 parent @top
        ordinal 5 hierarchy "top.switch" debug "switch" <{
      primitive_input_count = 3 : i64
    }>
    simulation.vpi_object.anchor @switches id 14 type 117 in 1 parent @top
        ordinal 6 hierarchy "top.sa" debug "sa" <{
      index_ranges = array<i64: -1, -1>
    }>
    simulation.vpi_object.anchor @switch_n1 id 15 type 55 in 1 parent @switches
        ordinal 0 hierarchy "top.sa[-1]" debug "sa[-1]" <{
      member_indices = array<i64: -1>, primitive_input_count = 2 : i64
    }>
    simulation.vpi_object.anchor @udp id 16 type 65 in 1 parent @top
        ordinal 7 hierarchy "top.udp" debug "udp" <{
      primitive_input_count = 4 : i64
    }>
    simulation.vpi_object.anchor @udps id 17 type 118 in 1 parent @top
        ordinal 8 hierarchy "top.ua" debug "ua" <{
      index_ranges = array<i64: 9, 9>
    }>
    simulation.vpi_object.anchor @udp_9 id 18 type 65 in 1 parent @udps
        ordinal 0 hierarchy "top.ua[9]" debug "ua[9]" <{
      member_indices = array<i64: 9>, primitive_input_count = 3 : i64
    }>

    simulation.vpi_object.anchor @event id 19 type 34 in 1 parent @top
        ordinal 9 hierarchy "top.event" debug "event"
    simulation.vpi_object.anchor @events id 20 type 129 in 1 parent @top
        ordinal 10 hierarchy "top.events" debug "events" <{
      index_ranges = array<i64: 1, 0, -1, 0>
    }>
    simulation.vpi_object.anchor @event_1_n1 id 21 type 34 in 1 parent @events
        ordinal 0 hierarchy "top.events[1][-1]" debug "events[1][-1]" <{
      member_indices = array<i64: 1, -1>
    }>
    simulation.vpi_object.anchor @event_1_0 id 22 type 34 in 1 parent @events
        ordinal 1 hierarchy "top.events[1][0]" debug "events[1][0]" <{
      member_indices = array<i64: 1, 0>
    }>
    simulation.vpi_object.anchor @event_0_n1 id 23 type 34 in 1 parent @events
        ordinal 2 hierarchy "top.events[0][-1]" debug "events[0][-1]" <{
      member_indices = array<i64: 0, -1>
    }>
    simulation.vpi_object.anchor @event_0_0 id 24 type 34 in 1 parent @events
        ordinal 3 hierarchy "top.events[0][0]" debug "events[0][0]" <{
      member_indices = array<i64: 0, 0>
    }>

    simulation.vpi_object.anchor @generated id 25 type 133 in 1 parent @top
        ordinal 11 hierarchy "top.generated" debug "generated" <{
      sparse_indices = array<i64: -3, 5>
    }>
    simulation.vpi_object.anchor @generated_n3 id 26 type 134 in 1 parent @generated
        ordinal 0 hierarchy "top.generated[-3]" debug "generated[-3]" <{
      member_indices = array<i64: -3>
    }>
    simulation.vpi_object.anchor @generated_5 id 27 type 134 in 1 parent @generated
        ordinal 1 hierarchy "top.generated[5]" debug "generated[5]" <{
      member_indices = array<i64: 5>
    }>
    simulation.vpi_object.anchor @empty_generated id 28 type 133 in 1 parent @top
        ordinal 12 hierarchy "top.empty_generated" debug "empty_generated" <{
      sparse_indices = array<i64>
    }>
    simulation.vpi_object.anchor @generated_child id 29 type 32 in 8 parent @generated_n3
        ordinal 0 hierarchy "top.generated[-3].child" debug "child" <{
      backing = #simulation.vpi_backing<kind = scope, id = 8 : i64>
    }>
    simulation.vpi_object.anchor @conditional id 30 type 134 in 1 parent @top
        ordinal 13 hierarchy "top.conditional" debug "conditional"
    simulation.vpi_object.anchor @conditional_child id 31 type 32 in 9 parent @conditional
        ordinal 0 hierarchy "top.conditional.child" debug "child" <{
      backing = #simulation.vpi_backing<kind = scope, id = 9 : i64>
    }>
    simulation.vpi_object.anchor @nested_generated id 32 type 133 in 1 parent @generated_n3
        ordinal 1 hierarchy "top.generated[-3].nested" debug "nested" <{
      sparse_indices = array<i64>
    }>
    simulation.vpi_object.anchor @interface_generated id 33 type 133 in 6 parent @i_2
        ordinal 0 hierarchy "top.i[2].generated" debug "generated" <{
      sparse_indices = array<i64>
    }>
    simulation.vpi_object.anchor @standalone id 34 type 602 in 10 ordinal 1
        hierarchy "standalone" debug "standalone" <{
      backing = #simulation.vpi_backing<kind = scope, id = 10 : i64>
    }>
    simulation.vpi_object.anchor @program_generated id 35 type 133 in 10 parent @standalone
        ordinal 0 hierarchy "standalone.generated" debug "generated" <{
      sparse_indices = array<i64>
    }>
    simulation.vpi_object.anchor @conditional_generated id 36 type 133 in 1 parent @conditional
        ordinal 1 hierarchy "top.conditional.generated" debug "generated" <{
      sparse_indices = array<i64>
    }>
    simulation.storage.decl 0 in 1 : !simulation.logic<4> design
        hierarchy "top.generated[-3].flags" debug "flags" <{vpi_type = #vector}>
    simulation.storage.decl 1 in 1 : !simulation.unpacked_array<1 : 0 x !simulation.logic<4>> design
        hierarchy "top.generated[-3].words" debug "words" <{vpi_type = #words}>
    simulation.storage.decl 2 in 1 : i32 design
        hierarchy "top.conditional.value" debug "value" <{vpi_type = #index}>
    simulation.storage.decl 3 in 1 : !simulation.unpacked_array<1 : 0 x !simulation.logic<4>> design
        hierarchy "top.words" debug "words" <{vpi_type = #words}>
    simulation.vpi_object.anchor @generated_flags id 37 type 48 in 1 parent @generated_n3
        ordinal 2 hierarchy "top.generated[-3].flags" debug "flags" <{
      backing = #simulation.vpi_backing<kind = storage, id = 0 : i64>
    }>
    simulation.vpi_object.anchor @generated_words id 38 type 116 in 1 parent @generated_n3
        ordinal 3 hierarchy "top.generated[-3].words" debug "words" <{
      backing = #simulation.vpi_backing<kind = storage, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @conditional_value id 39 type 612 in 1 parent @conditional
        ordinal 2 hierarchy "top.conditional.value" debug "value" <{
      backing = #simulation.vpi_backing<kind = storage, id = 2 : i64>
    }>
    simulation.vpi_object.anchor @anonymous_gate0 id 40 type 21 in 1 parent @conditional
        ordinal 3 hierarchy "" debug "" <{
      primitive_input_count = 2 : i64
    }> loc("primitives.sv":10:5)
    simulation.vpi_object.anchor @anonymous_gate1 id 41 type 21 in 1 parent @conditional
        ordinal 4 hierarchy "" debug "" <{
      primitive_input_count = 2 : i64
    }> loc("primitives.sv":11:5)
    simulation.vpi_object.anchor @generated_module_array id 43 type 112 in 1
        parent @generated_n3 ordinal 5 hierarchy "top.generated[-3].workers" debug "workers" <{
      index_ranges = array<i64: 0, 1>
    }>
    simulation.vpi_object.anchor @generated_module_0 id 44 type 32 in 11
        parent @generated_module_array ordinal 0 hierarchy "top.generated[-3].workers[0]" debug "workers[0]" <{
      backing = #simulation.vpi_backing<kind = scope, id = 11 : i64>,
      member_indices = array<i64: 0>
    }>
    simulation.vpi_object.anchor @generated_module_1 id 45 type 32 in 12
        parent @generated_module_array ordinal 1 hierarchy "top.generated[-3].workers[1]" debug "workers[1]" <{
      backing = #simulation.vpi_backing<kind = scope, id = 12 : i64>,
      member_indices = array<i64: 1>
    }>
    simulation.vpi_object.anchor @generated_interface_scope id 46 type 601 in 13
        parent @conditional ordinal 5 hierarchy "top.conditional.ifc" debug "ifc" <{
      backing = #simulation.vpi_backing<kind = scope, id = 13 : i64>
    }>
    simulation.vpi_object.anchor @generated_program_scope id 47 type 602 in 14
        parent @conditional ordinal 6 hierarchy "top.conditional.prog" debug "prog" <{
      backing = #simulation.vpi_backing<kind = scope, id = 14 : i64>
    }>
    simulation.vpi_object.anchor @named_assertion id 48 type 686 in 1
        parent @top ordinal 14 hierarchy "top.check" debug "check"
        {vpi_properties = #simulation.vpi_properties<[
          #simulation.vpi_property<selector = 649 : i32, value = false>,
          #simulation.vpi_property<selector = 663 : i32, value = 22 : i32>,
          #simulation.vpi_property<selector = 664 : i32, value = 19 : i32>]>}
        loc("assertions.sv":20:3)
    simulation.vpi_object.anchor @unnamed_assertion id 49 type 688 in 1
        parent @conditional ordinal 7 hierarchy "" debug ""
        {vpi_properties = #simulation.vpi_properties<[
          #simulation.vpi_property<selector = 649 : i32, value = true>,
          #simulation.vpi_property<selector = 659 : i32, value = true>,
          #simulation.vpi_property<selector = 664 : i32, value = 31 : i32>]>}
        loc("assertions.sv":30:4)
    simulation.vpi_object.anchor @other_assertion id 50 type 687 in 10
        parent @standalone ordinal 1 hierarchy "standalone.check" debug "check"
        loc(unknown)

    simulation.vpi_object.anchor @checked_package id 51 type 600 in 0
        ordinal 2 hierarchy "checks::" debug "checks"
    simulation.vpi_object.anchor @other_package id 52 type 600 in 0
        ordinal 3 hierarchy "other::" debug "other"

    simulation.vpi_object.anchor @temporal_spec id 64 type 656 in 10
        parent @other_assertion ordinal 0 hierarchy "" debug ""
    simulation.vpi_expression.decl @temporal_root id 6 type 39 in 10
        owned_by <kind = symbol, symbol = @temporal_spec> selector 657 handle ordinal 0
        <{op_type = 91 : i32, source_only, source_flags = 7 : i32}>
    simulation.vpi_expression.decl @temporal_operand id 7 type 39 in 10
        owned_by <kind = symbol, symbol = @temporal_root> selector 97 iterate ordinal 0
        <{op_type = 52 : i32, source_only, source_flags = 1 : i32}>
    simulation.vpi_expression.decl @temporal_lower id 8 type 7 in 10
        owned_by <kind = symbol, symbol = @temporal_root> selector 97 iterate ordinal 1
        : i32 <{vpi_type = #index,
          immutable_value = #simulation.frozen_constant<value = [2 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_expression.decl @temporal_upper id 9 type 7 in 10
        owned_by <kind = symbol, symbol = @temporal_root> selector 97 iterate ordinal 2
        <{source_only}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @temporal_spec>
        selector 657 handle ordinal 0 to <kind = symbol, symbol = @temporal_root>
    simulation.vpi_relation.decl <kind = symbol, symbol = @temporal_root>
        selector 97 iterate ordinal 0 to <kind = symbol, symbol = @temporal_operand>
    simulation.vpi_relation.decl <kind = symbol, symbol = @temporal_root>
        selector 97 iterate ordinal 1 to <kind = symbol, symbol = @temporal_lower>
    simulation.vpi_relation.decl <kind = symbol, symbol = @temporal_root>
        selector 97 iterate ordinal 2 to <kind = symbol, symbol = @temporal_upper>
    simulation.vpi_relation.decl <kind = symbol, symbol = @temporal_operand>
        selector 97 iterate ordinal 0 to <kind = net, id = 2 : i64>
        {simulation.vpi_expression_identifier = "net"}
    simulation.vpi_relation.decl <kind = symbol, symbol = @temporal_operand>
        selector 97 iterate ordinal 1 to <kind = net, id = 2 : i64>
        {simulation.vpi_expression_identifier = "net"}

    simulation.vpi_object.anchor @property_decl id 53 type 655 in 1
        parent @top ordinal 15 hierarchy "top.prop_decl" debug "prop_decl"
    simulation.vpi_object.anchor @decl_spec id 54 type 656 in 1
        parent @property_decl ordinal 0 hierarchy "" debug ""
    simulation.vpi_object.anchor @first_formal id 58 type 699 in 1
        parent @property_decl ordinal 1 hierarchy "" debug "first"
    simulation.vpi_object.anchor @second_formal id 59 type 699 in 1
        parent @property_decl ordinal 2 hierarchy "" debug "second" <{vpi_type = #index}>
    simulation.vpi_object.anchor @local_formal id 60 type 699 in 1
        parent @property_decl ordinal 3 hierarchy "" debug "local" <{vpi_type = #index}>
        {vpi_properties = #simulation.vpi_properties<[
          #simulation.vpi_property<selector = 20 : i32, value = 1 : i32>]>}
    simulation.vpi_expression.decl @formal_default id 4 type 7 in 1
        owned_by <kind = symbol, symbol = @second_formal> selector 102 handle ordinal 0
        : i32 <{vpi_type = #index,
          immutable_value = #simulation.frozen_constant<value = [3 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @second_formal>
        selector 102 handle ordinal 0 to <kind = symbol, symbol = @formal_default>
    simulation.vpi_object.anchor @other_decl id 61 type 655 in 1
        parent @top ordinal 16 hierarchy "top.other_prop" debug "other_prop"
    simulation.vpi_object.anchor @other_decl_spec id 62 type 656 in 1
        parent @other_decl ordinal 0 hierarchy "" debug ""
    simulation.vpi_expression.decl @case_property id 10 type 662 in 1
        owned_by <kind = symbol, symbol = @other_decl_spec> selector 657 handle ordinal 0
        <{source_only}>
    simulation.vpi_expression.decl @case_item id 11 type 905 in 1
        owned_by <kind = symbol, symbol = @case_property> selector 905 iterate ordinal 0
        <{source_only}>
    simulation.vpi_expression.decl @case_default id 12 type 905 in 1
        owned_by <kind = symbol, symbol = @case_property> selector 905 iterate ordinal 1
        <{source_only}>
    simulation.vpi_expression.decl @clocked_prop id 13 type 902 in 1
        owned_by <kind = symbol, symbol = @case_item> selector 657 handle ordinal 0
        <{source_only}>
    simulation.vpi_expression.decl @nested_clock_iff id 14 type 39 in 1
        owned_by <kind = symbol, symbol = @clocked_prop> selector 690 handle ordinal 0
        <{op_type = 68 : i32, source_only}>
    simulation.vpi_expression.decl @nested_clock id 15 type 39 in 1
        owned_by <kind = symbol, symbol = @nested_clock_iff> selector 97 iterate ordinal 0
        <{op_type = 39 : i32, source_only}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @other_decl_spec>
        selector 657 handle ordinal 0 to <kind = symbol, symbol = @case_property>
    simulation.vpi_relation.decl <kind = symbol, symbol = @case_property>
        selector 71 handle ordinal 0 to <kind = storage, id = 0 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @case_property>
        selector 905 iterate ordinal 0 to <kind = symbol, symbol = @case_item>
    simulation.vpi_relation.decl <kind = symbol, symbol = @case_property>
        selector 905 iterate ordinal 1 to <kind = symbol, symbol = @case_default>
    simulation.vpi_relation.decl <kind = symbol, symbol = @case_item>
        selector 102 iterate ordinal 0 to <kind = storage, id = 0 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @case_item>
        selector 102 iterate ordinal 1 to <kind = storage, id = 0 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @case_item>
        selector 657 handle ordinal 0 to <kind = symbol, symbol = @clocked_prop>
    simulation.vpi_relation.decl <kind = symbol, symbol = @case_default>
        selector 657 handle ordinal 0 to <kind = storage, id = 0 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @clocked_prop>
        selector 690 handle ordinal 0 to <kind = symbol, symbol = @nested_clock_iff>
    simulation.vpi_relation.decl <kind = symbol, symbol = @clocked_prop>
        selector 657 handle ordinal 0 to <kind = storage, id = 0 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @nested_clock>
        selector 97 iterate ordinal 0 to <kind = storage, id = 0 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @nested_clock_iff>
        selector 97 iterate ordinal 0 to <kind = symbol, symbol = @nested_clock>
    simulation.vpi_relation.decl <kind = symbol, symbol = @nested_clock_iff>
        selector 97 iterate ordinal 1 to <kind = storage, id = 0 : i64>
    simulation.vpi_object.anchor @other_formal id 63 type 699 in 1
        parent @other_decl ordinal 1 hierarchy "" debug "second" <{vpi_type = #index}>
    simulation.vpi_object.anchor @inline_spec id 55 type 656 in 1
        parent @named_assertion ordinal 0 hierarchy "" debug ""
    simulation.vpi_object.anchor @cover_property id 56 type 660 in 1
        parent @unnamed_assertion ordinal 0 hierarchy "" debug ""
    simulation.vpi_object.anchor @nested_property id 57 type 660 in 1
        parent @inline_spec ordinal 0 hierarchy "" debug ""
    simulation.vpi_relation.decl <kind = symbol, symbol = @cover_property>
        selector 655 handle ordinal 0 to <kind = symbol, symbol = @property_decl>
    simulation.vpi_relation.decl <kind = symbol, symbol = @cover_property>
        selector 89 iterate ordinal 0 to <kind = storage, id = 0 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @cover_property>
        selector 89 iterate ordinal 1 to <kind = storage, id = 0 : i64>
    simulation.vpi_expression.decl @third_actual id 5 type 7 in 1
        owned_by <kind = symbol, symbol = @cover_property> selector 89 iterate ordinal 2
        : i32 <{vpi_type = #index,
          immutable_value = #simulation.frozen_constant<value = [5 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @cover_property>
        selector 89 iterate ordinal 2 to <kind = symbol, symbol = @third_actual>
    simulation.vpi_relation.decl <kind = symbol, symbol = @nested_property>
        selector 655 handle ordinal 0 to <kind = symbol, symbol = @property_decl>
    simulation.vpi_relation.decl <kind = symbol, symbol = @decl_spec>
        selector 657 handle ordinal 0 to <kind = storage, id = 0 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @inline_spec>
        selector 689 handle ordinal 0 to <kind = storage, id = 0 : i64>
    simulation.vpi_expression.decl @cover_disable id 3 type 7 in 1
        owned_by <kind = symbol, symbol = @cover_property> selector 689 handle ordinal 0
        : !simulation.logic<1> <{vpi_type = #logic,
          immutable_value = #simulation.frozen_constant<value = [0 : i1, 0 : i1], isSigned = false> : !simulation.logic<1>}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @cover_property>
        selector 689 handle ordinal 0 to <kind = symbol, symbol = @cover_disable>

    simulation.vpi_expression.decl @assertion_clock id 2 type 39 in 1
        owned_by <kind = symbol, symbol = @named_assertion> selector 690 handle ordinal 0
        <{op_type = 39 : i32, source_only}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @named_assertion>
        selector 690 handle ordinal 0 to <kind = symbol, symbol = @assertion_clock>
    simulation.vpi_relation.decl <kind = symbol, symbol = @assertion_clock>
        selector 97 iterate ordinal 0 to <kind = storage, id = 0 : i64>

    simulation.vpi_object.anchor @ordered_seq id 65 type 661 in 1
        parent @top ordinal 17 hierarchy "top.ordered_seq" debug "ordered_seq"
    simulation.vpi_object.anchor @seq_default id 67 type 679 in 1
        parent @ordered_seq ordinal 1 hierarchy "" debug "second" <{vpi_type = #index}>
    simulation.vpi_object.anchor @seq_untyped id 66 type 679 in 1
        parent @ordered_seq ordinal 0 hierarchy "" debug "first"
    simulation.vpi_object.anchor @seq_input id 68 type 679 in 1
        parent @ordered_seq ordinal 2 hierarchy "" debug "input_local" <{vpi_type = #index}>
        {vpi_properties = #simulation.vpi_properties<[
          #simulation.vpi_property<selector = 20 : i32, value = 1 : i32>]>}
    simulation.vpi_object.anchor @seq_output id 69 type 679 in 1
        parent @ordered_seq ordinal 3 hierarchy "" debug "output_local" <{vpi_type = #index}>
        {vpi_properties = #simulation.vpi_properties<[
          #simulation.vpi_property<selector = 20 : i32, value = 2 : i32>]>}
    simulation.vpi_object.anchor @seq_inout id 70 type 679 in 1
        parent @ordered_seq ordinal 4 hierarchy "" debug "inout_local" <{vpi_type = #index}>
        {vpi_properties = #simulation.vpi_properties<[
          #simulation.vpi_property<selector = 20 : i32, value = 3 : i32>]>}
    simulation.vpi_object.anchor @plain_seq id 71 type 661 in 1
        parent @top ordinal 18 hierarchy "top.plain_seq" debug "plain_seq"
    simulation.vpi_object.anchor @prop_local id 72 type 612 in 1
        parent @property_decl ordinal 4 hierarchy "" debug "top" <{vpi_type = #index}>
    simulation.vpi_object.anchor @seq_local id 73 type 612 in 1
        parent @ordered_seq ordinal 5 hierarchy "" debug "scratch.slot" <{vpi_type = #index}>
    simulation.vpi_object.anchor @seq_array id 74 type 116 in 1
        parent @ordered_seq ordinal 6 hierarchy "" debug "words" <{vpi_type = #words}>
    simulation.vpi_expression.decl @seq_default_value id 16 type 7 in 1
        owned_by <kind = symbol, symbol = @seq_default> selector 102 handle ordinal 0
        : i32 <{vpi_type = #index,
          immutable_value = #simulation.frozen_constant<value = [2 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_expression.decl @seq_expr id 17 type 39 in 1
        owned_by <kind = symbol, symbol = @plain_seq> selector 102 handle ordinal 0
        <{op_type = 54 : i32, source_only, source_flags = 1 : i32}>
    simulation.vpi_expression.decl @seq_delay id 18 type 7 in 1
        owned_by <kind = symbol, symbol = @seq_expr> selector 97 iterate ordinal 2
        : i32 <{vpi_type = #index,
          immutable_value = #simulation.frozen_constant<value = [1 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @seq_default>
        selector 102 handle ordinal 0 to <kind = symbol, symbol = @seq_default_value>
    simulation.vpi_relation.decl <kind = symbol, symbol = @plain_seq>
        selector 102 handle ordinal 0 to <kind = symbol, symbol = @seq_expr>
    simulation.vpi_relation.decl <kind = symbol, symbol = @seq_expr>
        selector 97 iterate ordinal 0 to <kind = storage, id = 0 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @seq_expr>
        selector 97 iterate ordinal 1 to <kind = storage, id = 0 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @seq_expr>
        selector 97 iterate ordinal 2 to <kind = symbol, symbol = @seq_delay>

    simulation.vpi_object.anchor @callee_seq id 75 type 661 in 1
        parent @top ordinal 19 hierarchy "top.callee" debug "callee"
    simulation.vpi_object.anchor @event_0 id 76 type 679 in 1
        parent @callee_seq ordinal 0 hierarchy "" debug "first_event"
    simulation.vpi_object.anchor @event_1 id 77 type 679 in 1
        parent @callee_seq ordinal 1 hierarchy "" debug "second_event"
    simulation.vpi_object.anchor @sample_0 id 78 type 679 in 1
        parent @callee_seq ordinal 2 hierarchy "" debug "first_sample"
    simulation.vpi_object.anchor @sample_1 id 79 type 679 in 1
        parent @callee_seq ordinal 3 hierarchy "" debug "second_sample"
    simulation.vpi_object.anchor @caller_seq id 80 type 661 in 10
        parent @standalone ordinal 2 hierarchy "standalone.calls" debug "calls"
    simulation.vpi_expression.decl @seq_intersect id 19 type 39 in 10
        owned_by <kind = symbol, symbol = @caller_seq> selector 102 handle ordinal 0
        <{op_type = 55 : i32, source_only, source_flags = 1 : i32}>
    simulation.vpi_expression.decl @seq_call id 20 type 664 in 10
        owned_by <kind = symbol, symbol = @seq_intersect> selector 97 iterate ordinal 0
        <{source_only}>
    simulation.vpi_expression.decl @seq_empty_call id 21 type 664 in 10
        owned_by <kind = symbol, symbol = @seq_intersect> selector 97 iterate ordinal 1
        <{source_only}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @caller_seq>
        selector 102 handle ordinal 0 to <kind = symbol, symbol = @seq_intersect>
    simulation.vpi_relation.decl <kind = symbol, symbol = @seq_intersect>
        selector 97 iterate ordinal 0 to <kind = symbol, symbol = @seq_call>
    simulation.vpi_relation.decl <kind = symbol, symbol = @seq_intersect>
        selector 97 iterate ordinal 1 to <kind = symbol, symbol = @seq_empty_call>
    simulation.vpi_relation.decl <kind = symbol, symbol = @seq_call>
        selector 661 handle ordinal 0 to <kind = symbol, symbol = @callee_seq>
    simulation.vpi_relation.decl <kind = symbol, symbol = @seq_empty_call>
        selector 661 handle ordinal 0 to <kind = symbol, symbol = @plain_seq>
    simulation.vpi_relation.decl <kind = symbol, symbol = @seq_call>
        selector 89 iterate ordinal 0 to <kind = symbol, symbol = @event>
    simulation.vpi_relation.decl <kind = symbol, symbol = @seq_call>
        selector 89 iterate ordinal 1 to <kind = symbol, symbol = @event>
    simulation.vpi_relation.decl <kind = symbol, symbol = @seq_call>
        selector 89 iterate ordinal 2 to <kind = storage, id = 0 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @seq_call>
        selector 89 iterate ordinal 3 to <kind = storage, id = 0 : i64>

    simulation.vpi_object.anchor @multi_decl id 81 type 655 in 1
        parent @top ordinal 20 hierarchy "top.multi_decl" debug "multi_decl"
    simulation.vpi_object.anchor @multi_spec id 82 type 656 in 1
        parent @multi_decl ordinal 0 hierarchy "" debug ""
    simulation.vpi_expression.decl @multi_not id 22 type 39 in 1
        owned_by <kind = symbol, symbol = @multi_spec> selector 657 handle ordinal 0
        <{op_type = 3 : i32, source_only, source_flags = 1 : i32}>
    simulation.vpi_expression.decl @multi_seq id 23 type 658 in 1
        owned_by <kind = symbol, symbol = @multi_not> selector 97 iterate ordinal 0
        <{source_only, source_flags = 6 : i32}>
    simulation.vpi_expression.decl @first_segment id 24 type 659 in 1
        owned_by <kind = symbol, symbol = @multi_seq> selector 659 iterate ordinal 0
        <{source_only}>
    simulation.vpi_expression.decl @last_segment id 25 type 659 in 1
        owned_by <kind = symbol, symbol = @multi_seq> selector 659 iterate ordinal 1
        <{source_only, source_flags = 8 : i32}>
    simulation.vpi_expression.decl @first_event id 26 type 39 in 1
        owned_by <kind = symbol, symbol = @first_segment> selector 690 handle ordinal 0
        <{op_type = 39 : i32, source_only}>
    simulation.vpi_expression.decl @last_event id 27 type 39 in 1
        owned_by <kind = symbol, symbol = @last_segment> selector 690 handle ordinal 0
        <{op_type = 40 : i32, source_only}>
    simulation.vpi_expression.decl @local_concat id 28 type 39 in 1
        owned_by <kind = symbol, symbol = @first_segment> selector 102 handle ordinal 0
        <{op_type = 54 : i32, source_only, source_flags = 1 : i32}>
    simulation.vpi_expression.decl @local_min id 29 type 7 in 1
        owned_by <kind = symbol, symbol = @local_concat> selector 97 iterate ordinal 2
        : i32 <{vpi_type = #index,
          immutable_value = #simulation.frozen_constant<value = [2 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_expression.decl @local_max id 30 type 7 in 1
        owned_by <kind = symbol, symbol = @local_concat> selector 97 iterate ordinal 3
        : i32 <{vpi_type = #index,
          immutable_value = #simulation.frozen_constant<value = [3 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @multi_spec>
        selector 657 handle ordinal 0 to <kind = symbol, symbol = @multi_not>
    simulation.vpi_relation.decl <kind = symbol, symbol = @multi_not>
        selector 97 iterate ordinal 0 to <kind = symbol, symbol = @multi_seq>
    simulation.vpi_relation.decl <kind = symbol, symbol = @multi_seq>
        selector 659 iterate ordinal 0 to <kind = symbol, symbol = @first_segment>
    simulation.vpi_relation.decl <kind = symbol, symbol = @multi_seq>
        selector 659 iterate ordinal 1 to <kind = symbol, symbol = @last_segment>
    simulation.vpi_relation.decl <kind = symbol, symbol = @first_segment>
        selector 690 handle ordinal 0 to <kind = symbol, symbol = @first_event>
    simulation.vpi_relation.decl <kind = symbol, symbol = @first_segment>
        selector 102 handle ordinal 0 to <kind = symbol, symbol = @local_concat>
    simulation.vpi_relation.decl <kind = symbol, symbol = @last_segment>
        selector 690 handle ordinal 0 to <kind = symbol, symbol = @last_event>
    simulation.vpi_relation.decl <kind = symbol, symbol = @last_segment>
        selector 102 handle ordinal 0 to <kind = storage, id = 0 : i64>
        {simulation.vpi_expression_identifier = "flags"}
    simulation.vpi_relation.decl <kind = symbol, symbol = @first_event>
        selector 97 iterate ordinal 0 to <kind = storage, id = 0 : i64>
        {simulation.vpi_expression_identifier = "flags"}
    simulation.vpi_relation.decl <kind = symbol, symbol = @last_event>
        selector 97 iterate ordinal 0 to <kind = storage, id = 0 : i64>
        {simulation.vpi_expression_identifier = "flags"}
    simulation.vpi_relation.decl <kind = symbol, symbol = @local_concat>
        selector 97 iterate ordinal 0 to <kind = storage, id = 0 : i64>
        {simulation.vpi_expression_identifier = "flags"}
    simulation.vpi_relation.decl <kind = symbol, symbol = @local_concat>
        selector 97 iterate ordinal 1 to <kind = storage, id = 0 : i64>
        {simulation.vpi_expression_identifier = "flags"}
    simulation.vpi_relation.decl <kind = symbol, symbol = @local_concat>
        selector 97 iterate ordinal 2 to <kind = symbol, symbol = @local_min>
    simulation.vpi_relation.decl <kind = symbol, symbol = @local_concat>
        selector 97 iterate ordinal 3 to <kind = symbol, symbol = @local_max>

    simulation.vpi_object.anchor @matched_seq id 83 type 661 in 1
        parent @top ordinal 21 hierarchy "top.matched_seq" debug "matched_seq"
    simulation.vpi_object.anchor @matched_local id 84 type 612 in 1
        parent @matched_seq ordinal 0 hierarchy "" debug "sample" <{vpi_type = #index}>
    simulation.vpi_expression.decl @projected_flags id 31 type 48 in 1
        owned_by <kind = symbol, symbol = @matched_seq> selector 102 handle ordinal 0
        <{source_only, matched_subject = #simulation.vpi_ref<kind = storage, id = 0 : i64>}>
        {simulation.vpi_expression_identifier = "flags"}
    simulation.vpi_expression.decl @set_item id 32 type 3 in 1
        owned_by <kind = symbol, symbol = @projected_flags> selector 741 iterate ordinal 0
        <{op_type = 82 : i32, source_only}>
    simulation.vpi_expression.decl @increment_item id 33 type 3 in 1
        owned_by <kind = symbol, symbol = @projected_flags> selector 741 iterate ordinal 1
        <{op_type = 62 : i32, source_only}>
    simulation.vpi_expression.decl @match_value id 34 type 7 in 1
        owned_by <kind = symbol, symbol = @set_item> selector 82 handle ordinal 0
        : i32 <{vpi_type = #index,
          immutable_value = #simulation.frozen_constant<value = [42 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @matched_seq>
        selector 102 handle ordinal 0 to <kind = symbol, symbol = @projected_flags>
    simulation.vpi_relation.decl <kind = symbol, symbol = @projected_flags>
        selector 741 iterate ordinal 0 to <kind = symbol, symbol = @set_item>
    simulation.vpi_relation.decl <kind = symbol, symbol = @projected_flags>
        selector 741 iterate ordinal 1 to <kind = symbol, symbol = @increment_item>
    simulation.vpi_relation.decl <kind = symbol, symbol = @set_item>
        selector 77 handle ordinal 0 to <kind = symbol, symbol = @matched_local>
        {simulation.vpi_expression_identifier = "sample"}
    simulation.vpi_relation.decl <kind = symbol, symbol = @set_item>
        selector 82 handle ordinal 0 to <kind = symbol, symbol = @match_value>
    simulation.vpi_relation.decl <kind = symbol, symbol = @increment_item>
        selector 77 handle ordinal 0 to <kind = symbol, symbol = @matched_local>
        {simulation.vpi_expression_identifier = "sample"}

    simulation.vpi_object.anchor @compiled_match id 85 type 661 in 1
        parent @top ordinal 22 hierarchy "top.compiled_match" debug "compiled_match"
    simulation.vpi_expression.decl @call_subject id 35 type 48 in 1
        owned_by <kind = symbol, symbol = @compiled_match> selector 102 handle ordinal 0
        <{source_only, matched_subject = #simulation.vpi_ref<kind = storage, id = 0 : i64>}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @compiled_match>
        selector 102 handle ordinal 0 to <kind = symbol, symbol = @call_subject>
    simulation.vpi_relation.decl <kind = symbol, symbol = @call_subject>
        selector 741 iterate ordinal 0 to <kind = symbol, symbol = @first_match_call>
    simulation.vpi_relation.decl <kind = symbol, symbol = @call_subject>
        selector 741 iterate ordinal 1 to <kind = symbol, symbol = @second_match_call>
    simulation.vpi_call.decl @first_match_call id 1 in 1 scope 1 type 57 name "$display" <{is_match_item}> loc("match.sv":4:12)
    simulation.vpi_call.decl @second_match_call id 2 in 1 scope 1 type 57 name "$display" <{is_match_item}> loc("match.sv":4:25)
    // IEEE 1800-2023 16.11: a match item whose sequence has no reflected
    // projection.
    simulation.vpi_call.decl @unprojected_match_call id 3 in 1 scope 1 type 57 name "$display" <{is_match_item}> loc("match.sv":5:12)

    simulation.vpi_object.anchor @clocking id 86 type 650 in 1
        parent @top ordinal 23 hierarchy "top.clocking" debug "clocking"
        {vpi_properties = #simulation.vpi_properties<[
          #simulation.vpi_property<selector = 651 : i32, value = 50 : i32>,
          #simulation.vpi_property<selector = 652 : i32, value = 63 : i32>]>}
    simulation.vpi_expression.decl @clocking_control id 36 type 13 in 1
        owned_by <kind = symbol, symbol = @clocking> selector 690 handle ordinal 0
        <{source_only}> loc("clocking.sv":5:17)
    simulation.vpi_relation.decl <kind = symbol, symbol = @clocking>
        selector 690 handle ordinal 0 to <kind = symbol, symbol = @clocking_control>
    simulation.vpi_relation.decl <kind = symbol, symbol = @clocking_control>
        selector 71 handle ordinal 0 to <kind = symbol, symbol = @event>
    simulation.vpi_expression.decl @default_step_control id 37 type 11 in 1
        owned_by <kind = symbol, symbol = @clocking> selector 706 handle ordinal 0
        <{source_only}> loc("clocking.sv":6:11)
    simulation.vpi_expression.decl @default_step id 38 type 7 in 1
        owned_by <kind = symbol, symbol = @default_step_control> selector 72 handle ordinal 0
        <{source_only, source_flags = 32 : i32}> loc("clocking.sv":6:11)
    simulation.vpi_relation.decl <kind = symbol, symbol = @clocking>
        selector 706 handle ordinal 0 to <kind = symbol, symbol = @default_step_control>
    simulation.vpi_relation.decl <kind = symbol, symbol = @default_step_control>
        selector 72 handle ordinal 0 to <kind = symbol, symbol = @default_step>
    simulation.vpi_expression.decl @output_mtm_control id 39 type 11 in 1
        owned_by <kind = symbol, symbol = @clocking> selector 707 handle ordinal 0 <{source_only}>
    simulation.vpi_expression.decl @output_mtm id 40 type 39 in 1
        owned_by <kind = symbol, symbol = @output_mtm_control> selector 72 handle ordinal 0 : i32
        <{vpi_type = #index, op_type = 38 : i32, source_flags = 2 : i32}>
    simulation.vpi_expression.decl @typical_skew id 41 type 7 in 1
        owned_by <kind = symbol, symbol = @output_mtm> selector 97 iterate ordinal 1 : i32
        <{vpi_type = #index, immutable_value = #simulation.frozen_constant<value = [7 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_expression.decl @maximum_skew id 42 type 7 in 1
        owned_by <kind = symbol, symbol = @output_mtm> selector 97 iterate ordinal 2 : i32
        <{vpi_type = #index, immutable_value = #simulation.frozen_constant<value = [9 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @clocking>
        selector 707 handle ordinal 0 to <kind = symbol, symbol = @output_mtm_control>
    simulation.vpi_relation.decl <kind = symbol, symbol = @output_mtm_control>
        selector 72 handle ordinal 0 to <kind = symbol, symbol = @output_mtm>
    simulation.vpi_relation.decl <kind = symbol, symbol = @output_mtm>
        selector 97 iterate ordinal 0 to <kind = storage, id = 2 : i64>
        {simulation.vpi_expression_identifier = "value"}
    simulation.vpi_relation.decl <kind = symbol, symbol = @output_mtm>
        selector 97 iterate ordinal 1 to <kind = symbol, symbol = @typical_skew>
    simulation.vpi_relation.decl <kind = symbol, symbol = @output_mtm>
        selector 97 iterate ordinal 2 to <kind = symbol, symbol = @maximum_skew>
    simulation.vpi_object.anchor @global_clocking id 87 type 650 in 1
        parent @top ordinal 24 hierarchy "top.global_clocking" debug "global_clocking"
    simulation.vpi_relation.decl <kind = symbol, symbol = @top>
        selector 708 handle ordinal 0 to <kind = symbol, symbol = @global_clocking>
    simulation.vpi_relation.decl <kind = symbol, symbol = @top>
        selector 709 handle ordinal 0 to <kind = symbol, symbol = @clocking>
    simulation.vpi_object.anchor @generated_clocking id 88 type 650 in 1
        parent @conditional ordinal 8 hierarchy "top.conditional.cb" debug "cb"
    simulation.vpi_expression.decl @mixed_control id 45 type 11 in 1
        owned_by <kind = symbol, symbol = @generated_clocking> selector 707 handle ordinal 0 <{source_only}>
    simulation.vpi_expression.decl @mixed_mtm id 46 type 39 in 1
        owned_by <kind = symbol, symbol = @mixed_control> selector 72 handle ordinal 0 : f64
        <{vpi_type = #simulation.vpi_type<kind = realtime, isSigned = false,
           isFourState = false, range = [], children = [], childNames = []>,
          op_type = 38 : i32, source_flags = 2 : i32}>
    simulation.vpi_expression.decl @mixed_min id 47 type 7 in 1
        owned_by <kind = symbol, symbol = @mixed_mtm> selector 97 iterate ordinal 0 : i32
        <{vpi_type = #index, immutable_value = #simulation.frozen_constant<value = [1 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_expression.decl @mixed_typ id 48 type 7 in 1
        owned_by <kind = symbol, symbol = @mixed_mtm> selector 97 iterate ordinal 1 : f64
        <{vpi_type = #simulation.vpi_type<kind = realtime, isSigned = false,
          isFourState = false, range = [], children = [], childNames = []>,
          immutable_value = #simulation.frozen_constant<value = 1.000000e-01 : f64, isSigned = false> : f64}>
        {time_literal_spelling = "100ps"}
    simulation.vpi_expression.decl @mixed_max id 49 type 7 in 1
        owned_by <kind = symbol, symbol = @mixed_mtm> selector 97 iterate ordinal 2 : i32
        <{vpi_type = #index, immutable_value = #simulation.frozen_constant<value = [8 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @generated_clocking>
        selector 707 handle ordinal 0 to <kind = symbol, symbol = @mixed_control>
    simulation.vpi_relation.decl <kind = symbol, symbol = @mixed_control>
        selector 72 handle ordinal 0 to <kind = symbol, symbol = @mixed_mtm>
    simulation.vpi_relation.decl <kind = symbol, symbol = @mixed_mtm>
        selector 97 iterate ordinal 0 to <kind = symbol, symbol = @mixed_min>
    simulation.vpi_relation.decl <kind = symbol, symbol = @mixed_mtm>
        selector 97 iterate ordinal 1 to <kind = symbol, symbol = @mixed_typ>
    simulation.vpi_relation.decl <kind = symbol, symbol = @mixed_mtm>
        selector 97 iterate ordinal 2 to <kind = symbol, symbol = @mixed_max>
    simulation.vpi_object.anchor @clocking_sample id 89 type 651 in 1
        parent @clocking ordinal 0 hierarchy "" debug "sample.dot"
        {vpi_properties = #simulation.vpi_properties<[
          #simulation.vpi_property<selector = 20 : i32, value = 1 : i32>,
          #simulation.vpi_property<selector = 651 : i32, value = 13 : i32>,
          #simulation.vpi_property<selector = 652 : i32, value = 0 : i32>]>}
    simulation.vpi_object.anchor @generated_clocking_sample id 90 type 651 in 1
        parent @generated_clocking ordinal 0 hierarchy "" debug "sample.dot"
        {vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 20 : i32, value = 3 : i32>]>}
    simulation.vpi_relation.decl <kind = symbol, symbol = @clocking_sample>
        selector 102 handle ordinal 0 to <kind = storage, id = 0 : i64>
    simulation.vpi_expression.decl @clocking_time_control id 43 type 11 in 1
        owned_by <kind = symbol, symbol = @clocking_sample> selector 706 handle ordinal 0 <{source_only}>
    simulation.vpi_expression.decl @clocking_time id 44 type 7 in 1
        owned_by <kind = symbol, symbol = @clocking_time_control> selector 72 handle ordinal 0 : f64
        <{vpi_type = #simulation.vpi_type<kind = realtime, isSigned = false,
          isFourState = false, range = [], children = [], childNames = []>,
          immutable_value = #simulation.frozen_constant<value = 1.000000e-01 : f64, isSigned = false> : f64}>
        {time_literal_spelling = "100ps"}
    simulation.vpi_relation.decl <kind = symbol, symbol = @clocking_sample>
        selector 706 handle ordinal 0 to <kind = symbol, symbol = @clocking_time_control>
    simulation.vpi_relation.decl <kind = symbol, symbol = @clocking_time_control>
        selector 72 handle ordinal 0 to <kind = symbol, symbol = @clocking_time>
    simulation.vpi_relation.decl <kind = symbol, symbol = @generated_clocking_sample>
        selector 102 handle ordinal 0 to <kind = storage, id = 2 : i64>
    simulation.vpi_object.anchor @output_delay_parameter id 91 type 41 in 1
        parent @top ordinal 25 hierarchy "top.CLK_SKEW" debug "CLK_SKEW"
        <{vpi_type = #index,
          immutable_value = #simulation.frozen_constant<value = [3 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @generated_clocking_sample>
        selector 707 handle ordinal 0 to <kind = symbol, symbol = @output_delay_parameter>

    simulation.code_unit.decl 1 in 1 initial hierarchy "top.run"
    simulation.statement.decl 2 in 1 scope 1 type 665
        {vpi_properties = #simulation.vpi_properties<[
          #simulation.vpi_property<selector = 657 : i32, value = 1 : i32>,
          #simulation.vpi_property<selector = 664 : i32, value = 27 : i32>]>}
        loc("assertions.sv":41:5)
    simulation.vpi_statement_relation.decl code_unit 1 type 24 selector 104 ordinal 0 modes 1 to 2
    simulation.vpi_relation.decl <kind = statement, id = 2 : i64>
        selector 102 handle ordinal 0 to <kind = storage, id = 0 : i64>
    simulation.code_unit.decl 2 in 0 function hierarchy "checks::check"
    simulation.statement.decl 3 in 2 scope 0 type 694
        {simulation.vpi_anchor = @checked_package} loc("assertions.sv":50:3)
    simulation.vpi_statement_relation.decl code_unit 2 type 20 selector 104 ordinal 0 modes 1 to 3
    simulation.func private @package_check(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      simulation.return
    }
    simulation.code_unit.decl 3 in 0 function hierarchy "other::check"
    simulation.statement.decl 4 in 3 scope 0 type 695
        {simulation.vpi_anchor = @other_package} loc("assertions.sv":60:3)
    simulation.vpi_statement_relation.decl code_unit 3 type 20 selector 104 ordinal 0 modes 1 to 4
    simulation.vpi_relation.decl <kind = statement, id = 4 : i64>
        selector 745 handle ordinal 0 to <kind = symbol, symbol = @other_package>
    simulation.func private @other_check(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      simulation.return
    }
    simulation.statement.decl 5 in 1 scope 1 type 33 name "pass_action"
        <{is_scope}> loc("assertions.sv":20:15)
    simulation.statement.decl 6 in 1 scope 1 type 38 parent 5 loc("assertions.sv":21:7)
    simulation.statement.decl 7 in 1 scope 1 type 38 loc("assertions.sv":22:10)
    simulation.statement_site.decl 1 on 5 phase 0
    simulation.vpi_statement_relation.decl anchor 48 type 686 selector 104 ordinal 0 modes 1 to 5
    simulation.vpi_statement_relation.decl statement 5 type 33 selector 104 ordinal 0 modes 2 to 6
    simulation.vpi_statement_relation.decl anchor 48 type 686 selector 73 ordinal 0 modes 1 to 7

    simulation.code_unit.decl 4 in 10 initial hierarchy "standalone.run"
    simulation.statement.decl 8 in 4 scope 10 type 38 loc("assertions.sv":70:10)
    simulation.vpi_statement_relation.decl anchor 50 type 687 selector 73 ordinal 0 modes 1 to 8
    simulation.func private @standalone_run(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      simulation.return
    }

    simulation.func @static_arrays_process(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}
