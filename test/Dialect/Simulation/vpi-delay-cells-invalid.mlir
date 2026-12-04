// RUN: talos-opt %s --split-input-file --verify-diagnostics

// IEEE 1800-2023 38.32: under --vpi=full, a VPI-writable object's code loads
// its active delays from delay cells, 2-state i64 words of the design's state.
module {
  // expected-error @+1 {{requires one to three distinct storage IDs on a VPI anchor or function}}
  func.func @wrong_holder() attributes {simulation.vpi_delay_cells = array<i64: 0>} {
    return
  }
}

// -----

module {
  // expected-error @+1 {{requires one to three distinct storage IDs on a VPI anchor or function}}
  simulation.func @four_cells(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
      <{entry_kind = 12 : i32}>
      attributes {simulation.vpi_delay_cells = array<i64: 0, 1, 2, 3>} {
    simulation.return
  }
}

// -----

module {
  // expected-error @+1 {{requires one to three distinct storage IDs on a VPI anchor or function}}
  simulation.func @repeated_cell(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
      <{entry_kind = 12 : i32}>
      attributes {simulation.vpi_delay_cells = array<i64: 0, 0>} {
    simulation.return
  }
}

// -----

// A declared initial value belongs on 2-state integer storage of its type.
module {
  simulation.design @four_state_initial {
    simulation.scope.decl 0 hierarchy "$root"
    // expected-error @+1 {{requires a value of its 2-state integer storage's type}}
    simulation.storage.decl 0 in 0 : !simulation.logic<64> design
        hierarchy "cell" {simulation.initial_value = 4 : i64}
  }
}

// -----

module {
  simulation.design @narrow_initial {
    simulation.scope.decl 0 hierarchy "$root"
    // expected-error @+1 {{requires a value of its 2-state integer storage's type}}
    simulation.storage.decl 0 in 0 : i64 design hierarchy "cell"
        {simulation.initial_value = 4 : i32}
  }
}

// -----

module {
  simulation.design @not_writable {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.storage.decl 0 in 1 : i64 design hierarchy "cell"
        {simulation.initial_value = 4 : i64}
    // expected-error @+1 {{delay cells require a VPI-writable primitive or timing check}}
    simulation.vpi_object.anchor @module id 0 type 32 in 1 ordinal 0
        hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }> {simulation.vpi_delay_cells = array<i64: 0>}
  }
}

// -----

// A gate has one cell per expanded delay: rise, fall and turn-off.
module {
  simulation.design @one_cell_for_three_delays {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 1 in 1 continuous hierarchy "top.g"
        {simulation.vpi_primitive_delay_source = @gate}
    simulation.storage.decl 0 in 1 : i64 design hierarchy "cell"
        {simulation.initial_value = 2 : i64}
    simulation.vpi_object.anchor @module id 0 type 32 in 1 ordinal 0
        hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    // expected-error @+1 {{requires one delay cell per writable delay}}
    simulation.vpi_object.anchor @gate id 1 type 21 in 1 parent @module
        ordinal 0 hierarchy "top.g" debug "g" <{primitive_input_count = 1 : i64}>
        {simulation.vpi_delay_cells = array<i64: 0>,
        simulation.vpi_primitive_delay_code_unit = 1 : i64,
        simulation.vpi_primitive_delay_write_policy = 4096 : i32,
        simulation.vpi_primitive_delays = array<i64: 2>}
  }
}

// -----

// A combined check has one cell per limit.
module {
  simulation.design @one_cell_for_two_limits {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.storage.decl 0 in 1 : i64 design hierarchy "cell"
        {simulation.initial_value = 2 : i64}
    simulation.vpi_object.anchor @module id 0 type 32 in 1 ordinal 0
        hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    // expected-error @+1 {{requires one delay cell per writable delay}}
    simulation.vpi_object.anchor @check id 1 type 61 in 1 parent @module
        ordinal 0 hierarchy "" debug "" {simulation.vpi_delay_cells = array<i64: 0>,
        simulation.vpi_timing_check_limits = array<i64: 2, 3>,
        simulation.vpi_timing_check_write_policy = 4096 : i32,
        vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 38 : i32, value = 8 : i32>]>}
  }
}

// -----

// An object VPI never writes loads exactly its compiled delays.
module {
  simulation.design @wrong_start {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 1 in 1 continuous hierarchy "top.g"
        {simulation.vpi_primitive_delay_source = @gate}
    simulation.storage.decl 0 in 1 : i64 design hierarchy "rise"
        {simulation.initial_value = 2 : i64}
    simulation.storage.decl 1 in 1 : i64 design hierarchy "fall"
        {simulation.initial_value = 2 : i64}
    simulation.storage.decl 2 in 1 : i64 design hierarchy "turnoff"
        {simulation.initial_value = 5 : i64}
    simulation.vpi_object.anchor @module id 0 type 32 in 1 ordinal 0
        hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    // expected-error @+1 {{delay cells must be design i64 storage starting at the delays}}
    simulation.vpi_object.anchor @gate id 1 type 21 in 1 parent @module
        ordinal 0 hierarchy "top.g" debug "g" <{primitive_input_count = 1 : i64}>
        {simulation.vpi_delay_cells = array<i64: 0, 1, 2>,
        simulation.vpi_primitive_delay_code_unit = 1 : i64,
        simulation.vpi_primitive_delay_write_policy = 4096 : i32,
        simulation.vpi_primitive_delays = array<i64: 2>}
  }
}

// -----

module {
  simulation.design @missing_storage {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 1 in 1 continuous hierarchy "top.g"
        {simulation.vpi_primitive_delay_source = @gate}
    simulation.vpi_object.anchor @module id 0 type 32 in 1 ordinal 0
        hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    // expected-error @+1 {{delay cells must be design i64 storage starting at the delays}}
    simulation.vpi_object.anchor @gate id 1 type 21 in 1 parent @module
        ordinal 0 hierarchy "top.g" debug "g" <{primitive_input_count = 1 : i64}>
        {simulation.vpi_delay_cells = array<i64: 7, 8, 9>,
        simulation.vpi_primitive_delay_code_unit = 1 : i64,
        simulation.vpi_primitive_delay_write_policy = 4096 : i32,
        simulation.vpi_primitive_delays = array<i64: 2>}
  }
}

// -----

module {
  simulation.design @shared_cell {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.storage.decl 0 in 1 : i64 design hierarchy "cell"
        {simulation.initial_value = 4 : i64}
    simulation.vpi_object.anchor @module id 0 type 32 in 1 ordinal 0
        hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @first id 1 type 61 in 1 parent @module
        ordinal 0 hierarchy "" debug "" {simulation.vpi_delay_cells = array<i64: 0>,
        simulation.vpi_timing_check_limits = array<i64: 4>,
        simulation.vpi_timing_check_write_policy = 4096 : i32,
        vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 38 : i32, value = 1 : i32>]>}
    // expected-error @+1 {{shares a delay cell with another object}}
    simulation.vpi_object.anchor @second id 2 type 61 in 1 parent @module
        ordinal 1 hierarchy "" debug "" {simulation.vpi_delay_cells = array<i64: 0>,
        simulation.vpi_timing_check_limits = array<i64: 4>,
        simulation.vpi_timing_check_write_policy = 4096 : i32,
        vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 38 : i32, value = 1 : i32>]>}
  }
}

// -----

// A timing check's limits are loaded by its own coordinator.
module {
  simulation.design @outside_coordinator {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 1 in 1 function hierarchy "top.reader"
    simulation.storage.decl 0 in 1 : i64 design hierarchy "cell"
        {simulation.initial_value = 4 : i64}
    simulation.vpi_object.anchor @module id 0 type 32 in 1 ordinal 0
        hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @check id 1 type 61 in 1 parent @module
        ordinal 0 hierarchy "" debug "" {simulation.vpi_delay_cells = array<i64: 0>,
        simulation.vpi_timing_check_limits = array<i64: 4>,
        simulation.vpi_timing_check_write_policy = 12288 : i32,
        vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 38 : i32, value = 1 : i32>]>,
        simulation.vpi_timing_check_limit_corners = array<i64: 1, 4, 4, 4>}
    // expected-error @+1 {{reads a timing check's delay cells outside its coordinator}}
    simulation.func private @reader(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.vpi_delay_cells = array<i64: 0>} {
      simulation.return
    }
  }
}

// -----

// Redirect both the capture and the cell metadata to the other timing check.
module {
  simulation.design @crossed_timing_checks {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 1 in 1 function hierarchy "top.left"
    simulation.storage.decl 0 in 1 : i64 design hierarchy "left_limit"
        {simulation.initial_value = 4 : i64}
    simulation.storage.decl 1 in 1 : i64 design hierarchy "right_limit"
        {simulation.initial_value = 5 : i64}
    simulation.vpi_object.anchor @module id 0 type 32 in 1 ordinal 0
        hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @left id 1 type 61 in 1 parent @module
        ordinal 0 hierarchy "" debug "" {
        simulation.vpi_delay_cells = array<i64: 0>,
        simulation.vpi_timing_check_limits = array<i64: 4>,
        simulation.vpi_timing_check_write_policy = 4096 : i32,
        vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 38 : i32, value = 1 : i32>]>}
    simulation.vpi_object.anchor @right id 2 type 61 in 1 parent @module
        ordinal 1 hierarchy "" debug "" {
        simulation.vpi_delay_cells = array<i64: 1>,
        simulation.vpi_timing_check_limits = array<i64: 5>,
        simulation.vpi_timing_check_write_policy = 4096 : i32,
        vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 38 : i32, value = 1 : i32>]>}
    // expected-error @+1 {{reads the delay cells of another timing check}}
    simulation.func private @left_coordinator(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %limit: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.timing_check_coordinator,
                    simulation.vpi_anchor = @left,
                    simulation.vpi_delay_cells = array<i64: 1>} {
      %ticks = simulation.ref.load %limit : !simulation.ref<i64> -> i64
      simulation.return
    }
  }
}

// -----

// A coordinator reads all of one object's cells.
module {
  simulation.design @partial_read {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 1 in 1 function hierarchy "top.reader"
    simulation.storage.decl 0 in 1 : i64 design hierarchy "setup"
        {simulation.initial_value = 2 : i64}
    simulation.storage.decl 1 in 1 : i64 design hierarchy "hold"
        {simulation.initial_value = 3 : i64}
    simulation.vpi_object.anchor @module id 0 type 32 in 1 ordinal 0
        hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @check id 1 type 61 in 1 parent @module
        ordinal 0 hierarchy "" debug "" {simulation.vpi_delay_cells = array<i64: 0, 1>,
        simulation.vpi_timing_check_limits = array<i64: 2, 3>,
        simulation.vpi_timing_check_write_policy = 4096 : i32,
        vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 38 : i32, value = 8 : i32>]>}
    // expected-error @+1 {{reads delay cells no anchor owns}}
    simulation.func private @reader(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.timing_check_coordinator, simulation.vpi_delay_cells = array<i64: 0>} {
      simulation.return
    }
  }
}

// -----

module {
  simulation.design @unowned {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 1 in 1 function hierarchy "top.reader"
    simulation.storage.decl 0 in 1 : i64 design hierarchy "cell"
        {simulation.initial_value = 4 : i64}
    simulation.vpi_object.anchor @module id 0 type 32 in 1 ordinal 0
        hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @check id 1 type 61 in 1 parent @module
        ordinal 0 hierarchy "" debug "" {simulation.vpi_delay_cells = array<i64: 0>,
        simulation.vpi_timing_check_limits = array<i64: 4>,
        simulation.vpi_timing_check_write_policy = 4096 : i32,
        vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 38 : i32, value = 1 : i32>]>}
    // expected-error @+1 {{reads delay cells no anchor owns}}
    simulation.func private @reader(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.timing_check_coordinator, simulation.vpi_delay_cells = array<i64: 1>} {
      simulation.return
    }
  }
}

// -----

// Only a gate's own actor reads the gate's cells.
module {
  simulation.design @foreign_actor {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 1 in 1 continuous hierarchy "top.g"
        {simulation.vpi_primitive_delay_source = @gate}
    simulation.code_unit.decl 2 in 1 continuous hierarchy "top.other"
    simulation.storage.decl 0 in 1 : i64 design hierarchy "rise"
        {simulation.initial_value = 2 : i64}
    simulation.storage.decl 1 in 1 : i64 design hierarchy "fall"
        {simulation.initial_value = 2 : i64}
    simulation.storage.decl 2 in 1 : i64 design hierarchy "turnoff"
        {simulation.initial_value = 2 : i64}
    simulation.vpi_object.anchor @module id 0 type 32 in 1 ordinal 0
        hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @gate id 1 type 21 in 1 parent @module
        ordinal 0 hierarchy "top.g" debug "g" <{primitive_input_count = 1 : i64}>
        {simulation.vpi_delay_cells = array<i64: 0, 1, 2>,
        simulation.vpi_primitive_delay_code_unit = 1 : i64,
        simulation.vpi_primitive_delay_write_policy = 4096 : i32,
        simulation.vpi_primitive_delays = array<i64: 2>}
    // expected-error @+1 {{reads the delay cells of another primitive's actor}}
    simulation.func private @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 7 : i32}>
        attributes {simulation.vpi_delay_cells = array<i64: 0, 1, 2>} {
      simulation.return
    }
  }
}

// -----

// The dialect declares a timing check's write policy as an integer.
module {
  simulation.design @policy_kind {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.vpi_object.anchor @module id 0 type 32 in 1 ordinal 0
        hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    // expected-error @+1 {{attribute 'simulation.vpi_timing_check_write_policy' has the wrong payload kind}}
    simulation.vpi_object.anchor @check id 1 type 61 in 1 parent @module
        ordinal 0 hierarchy "" debug "" {
        simulation.vpi_timing_check_limits = array<i64: 4>,
        simulation.vpi_timing_check_write_policy = "12288",
        vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 38 : i32, value = 1 : i32>]>}
  }
}
