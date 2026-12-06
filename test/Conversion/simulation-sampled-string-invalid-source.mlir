// RUN: talos-opt %s --split-input-file --verify-diagnostics --encode-talos-sim-to-bytecode='vpi=off require-bytecode=true' -o /dev/null

// IEEE 1800-2023 16.5.1 (lrm-2023.txt:25521–25534) uses the current
// value of an automatic variable. A Preponed read of its slot is invalid.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @invalid_automatic_string {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.initial" <{internal}>
    simulation.storage.decl 0 in 0 : !simulation.string automatic
        hierarchy "top.automatic_string"

    simulation.func @initial(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32, internal}> {
      %automatic = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.string>
      // expected-error @+1 {{sampled strings require scalar static storage}}
      %saved = simulation.assert.sampled_read %ctx from %automatic
          : (!simulation.context, !simulation.ref<!simulation.string>) -> !simulation.string
      simulation.return
    }
  }
}

// -----

!record = !simulation.unpacked_struct<[
    #simulation.field<name = "pad", type = i32, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "text", type = !simulation.string, ordinal = 1, packedOffset = 0>]>

// The implementation traces whole string slots only. This IR must fail
// before a read could reach an untraced snapshot member.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @invalid_struct_string {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.initial" <{internal}>
    simulation.storage.decl 0 in 0 : !record design
        hierarchy "top.record_value"

    simulation.func @initial(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32, internal}> {
      %record = simulation.context.storage %ctx[0] : !simulation.ref<!record>
      %member = simulation.ref.subelement %record[[1]]
          : !simulation.ref<!record> -> !simulation.ref<!simulation.string>
      // expected-error @+1 {{sampled strings require scalar static storage}}
      %saved = simulation.assert.sampled_read %ctx from %member
          : (!simulation.context, !simulation.ref<!simulation.string>) -> !simulation.string
      simulation.return
    }
  }
}
