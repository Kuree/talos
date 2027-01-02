// RUN: talos -emit-raw-talos --top=top %s | FileCheck %s

// A definition with a required parameter is semantically checked by slang in
// an uninstantiated context. Parameter-dependent member types are deliberately
// unavailable there and use ErrorType recovery nodes; they are not errors in
// the selected design.
interface parameterized #(parameter int WIDTH);
  function automatic bit [WIDTH-1:0] pass(bit [WIDTH-1:0] value);
    return value;
  endfunction
endinterface

module top;
endmodule

// CHECK: talos.sv.symbol.instance @{{[^ ]+}} <{hierarchical_name = "$unit"
// CHECK-SAME: is_uninstantiated = true
// CHECK: talos.sv.symbol.subroutine @{{[^ ]+}} <{
// CHECK-SAME: name = "pass"
// CHECK-SAME: semantic_type = !talos.subroutine<(!talos.error<false>) -> !talos.error<false>, false>
// CHECK: talos.sv.symbol.formal_argument @{{[^ ]+}} <{
// CHECK-SAME: name = "value"
// CHECK-SAME: semantic_type = !talos.error<false>
