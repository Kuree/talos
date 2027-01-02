// RUN: talos -emit-talos %s | FileCheck %s --check-prefix=SLANG
// RUN: talos -emit-talos %s | FileCheck %s --check-prefix=TALOS

module sva_semantic_import(
    input logic clk,
    input logic rst_n,
    input logic req,
    input logic ack,
    input int initial_count);
  default clocking cb @(posedge clk);
  endclocking
  default disable iff (!rst_n);

  sequence response;
    ack;
  endsequence

  property typed(event sampling, logic request, sequence consequent);
    @sampling request |-> ##[1:3] consequent;
  endproperty

  property defaulted(logic request = req);
    request |-> ##1 ack;
  endproperty

  sequence with_local(logic request);
    int seen = 0;
    (request, seen = seen + 1) ##1 ack;
  endsequence

  property recursive(int countdown);
    @(posedge clk) countdown == 0 or (countdown > 0 |=> recursive(countdown));
  endproperty

  typed_a: assert property (typed(posedge clk, req, response));
  defaulted_a: assert property (defaulted());
  local_a: assert property (with_local(req));
  recursive_a: assert property (recursive(initial_count));
endmodule

// SLANG: talos.sv.symbol.clocking_block
// SLANG-SAME: is_default = true
// SLANG-SAME: is_global = false
// SLANG-SAME: name = "cb"
// SLANG: talos.sv.symbol.sequence
// SLANG-SAME: default_clocking_path = "sva_semantic_import.cb"
// SLANG-SAME: has_default_instance = true
// SLANG-SAME: name = "response"
// SLANG-SAME: port_count = 0 : i64
// SLANG: talos.sv.symbol.property
// SLANG-SAME: default_clocking_path = "sva_semantic_import.cb"
// SLANG-SAME: has_default_instance = false
// SLANG-SAME: name = "typed"
// SLANG-SAME: port_count = 3 : i64
// SLANG-SAME: port_paths = ["sva_semantic_import.typed.sampling", "sva_semantic_import.typed.request", "sva_semantic_import.typed.consequent"]
// SLANG: talos.sv.symbol.assertion_port
// SLANG-SAME: has_default_value = false
// SLANG-SAME: semantic_type = !talos.event
// SLANG: talos.sv.symbol.assertion_port
// SLANG-SAME: has_default_value = false
// SLANG-SAME: semantic_type = !talos.integral<1, false, true
// SLANG: talos.sv.symbol.assertion_port
// SLANG-SAME: has_default_value = false
// SLANG-SAME: semantic_type = !talos.sequence
// SLANG: talos.sv.symbol.property
// SLANG-SAME: has_default_instance = true
// SLANG-SAME: name = "defaulted"
// SLANG: talos.sv.symbol.assertion_port
// SLANG-SAME: has_default_value = true
// SLANG: talos.sv.statement.concurrent_assertion
// SLANG-SAME: default_clocking_path = "sva_semantic_import.cb"
// SLANG-SAME: has_default_disable = true
// SLANG: talos.sv.expression.unary_op
// SLANG: talos.sv.expression.assertion_instance
// SLANG-SAME: argument_count = 3 : i64
// SLANG-SAME: argument_formal_paths = ["sva_semantic_import.typed.sampling", "sva_semantic_import.typed.request", "sva_semantic_import.typed.consequent"]
// SLANG-SAME: argument_kinds = array<i64: 2, 0, 1>
// SLANG-SAME: has_expanded_body = true
// SLANG-SAME: referenced_path = "sva_semantic_import.typed"
// SLANG: talos.sv.assertion.clocking
// SLANG: talos.sv.expression.assertion_instance <{{.*}}local_variable_count = 1 : i64
// SLANG-SAME: local_variable_has_initializer = array<i64: 1>
// SLANG-SAME: local_variable_paths = ["sva_semantic_import.with_local.seen"]
// SLANG-SAME: referenced_path = "sva_semantic_import.with_local"
// SLANG: talos.sv.expression.assertion_instance <{{.*}}has_expanded_body = false
// SLANG-SAME: is_recursive_property = true
// SLANG-SAME: referenced_path = "sva_semantic_import.recursive"

// TALOS: talos.sv.symbol.clocking_block
// TALOS-SAME: is_default = true
// TALOS-SAME: is_global = false
// TALOS: talos.sv.symbol.property
// TALOS-SAME: default_clocking_path = "sva_semantic_import.cb"
// TALOS-SAME: name = "typed"
// TALOS-SAME: port_count = 3 : i64
// TALOS: talos.sv.statement.concurrent_assertion
// TALOS-SAME: default_clocking_path = "sva_semantic_import.cb"
// TALOS-SAME: has_default_disable = true
// TALOS: talos.sv.expression.assertion_instance
// TALOS-SAME: argument_count = 3 : i64
// TALOS-SAME: argument_kinds = array<i64: 2, 0, 1>
// TALOS-SAME: referenced_path = "sva_semantic_import.typed"
// TALOS: talos.sv.expression.assertion_instance <{{.*}}has_expanded_body = false
// TALOS-SAME: is_recursive_property = true
// TALOS-SAME: referenced_path = "sva_semantic_import.recursive"
