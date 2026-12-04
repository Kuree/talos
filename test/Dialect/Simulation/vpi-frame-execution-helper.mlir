// RUN: talos-opt %s --split-input-file --verify-diagnostics -o /dev/null

// Native outlining, eval bodies and their specializations copy a source body
// into an internal execution helper unit. The frame probes copied with it keep
// naming the source unit whose procedural scopes they describe (IEEE 1800-2023
// 37.43 detail 1), and its automatic bindings belong to those frames.
#word = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @helper {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 44 in 1 always hierarchy "top.always"
    simulation.code_unit.decl 46 in 1 function hierarchy "top.always.__talos_eval_body_0" debug "generated native eval body" <{internal}>
    simulation.statement.decl 11 in 44 scope 1 type 33 name "blk" <{is_scope}>
    simulation.statement_site.decl 1 on 11 phase 0
    simulation.vpi_local.decl @local id 19 in 44 scope 1 within 11 ordinal 0 hierarchy "top.always.blk.value" debug "value" : i32 <{vpi_type = #word}>
    simulation.func @eval(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 46 : i64}> {
      %value = arith.constant 23 : i32
      %local = simulation.ref.alloc %value : i32 -> !simulation.ref<i32>
      %root = simulation.vpi.frame.enter %ctx unit 44
      %scope = simulation.vpi.frame.enter %ctx unit 44 within 11
      simulation.vpi.frame.bind %ctx, %local to @local : !simulation.ref<i32>
      simulation.vpi.frame.leave %ctx, %scope observing(%local : !simulation.ref<i32>)
      simulation.vpi.frame.leave %ctx, %root
      simulation.return
    }
  }
}

// -----

// A helper is no source activation: no probe may name one as its source.
module {
  simulation.design @helper {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 44 in 1 always hierarchy "top.always"
    simulation.code_unit.decl 46 in 1 function hierarchy "top.always.__talos_eval_body_0" debug "generated native eval body" <{internal}>
    simulation.code_unit.decl 47 in 1 function hierarchy "top.always.__talos_eval_body_1" debug "generated native eval body" <{internal}>
    simulation.func @eval(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 46 : i64}> {
      // expected-error @+1 {{entry must name its exact executable code unit or the source unit copied into its execution helper}}
      %root = simulation.vpi.frame.enter %ctx unit 47
      simulation.return
    }
  }
}

// -----

// A nested scope belongs to the named source unit.
module {
  simulation.design @helper {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 44 in 1 always hierarchy "top.always"
    simulation.code_unit.decl 45 in 1 always hierarchy "top.other"
    simulation.code_unit.decl 46 in 1 function hierarchy "top.always.__talos_eval_body_0" debug "generated native eval body" <{internal}>
    simulation.statement.decl 12 in 45 scope 1 type 33 name "blk" <{is_scope}>
    simulation.func @eval(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 46 : i64}> {
      // expected-error @+1 {{statement belongs to a different lexical code unit}}
      %scope = simulation.vpi.frame.enter %ctx unit 44 within 12
      simulation.return
    }
  }
}

// -----

// A helper binds only the automatics of a source frame it carries.
#word = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @helper {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 44 in 1 always hierarchy "top.always"
    simulation.code_unit.decl 45 in 1 always hierarchy "top.other"
    simulation.code_unit.decl 46 in 1 function hierarchy "top.always.__talos_eval_body_0" debug "generated native eval body" <{internal}>
    simulation.vpi_local.decl @local id 19 in 45 scope 1 ordinal 0 hierarchy "top.other.value" debug "value" : i32 <{vpi_type = #word}>
    simulation.func @eval(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 46 : i64}> {
      %value = arith.constant 23 : i32
      %local = simulation.ref.alloc %value : i32 -> !simulation.ref<i32>
      %root = simulation.vpi.frame.enter %ctx unit 44
      // expected-error @+1 {{local declaration belongs to a different lexical code unit}}
      simulation.vpi.frame.bind %ctx, %local to @local : !simulation.ref<i32>
      simulation.vpi.frame.leave %ctx, %root observing(%local : !simulation.ref<i32>)
      simulation.return
    }
  }
}
