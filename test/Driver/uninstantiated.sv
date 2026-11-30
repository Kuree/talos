// RUN: talos -emit-slang %s | talos-opt | FileCheck %s --check-prefix=SOURCE
// RUN: talos -emit-talos %s | talos-opt | FileCheck %s --check-prefix=TARGET \
// RUN:   --implicit-check-not='is_uninstantiated = true' \
// RUN:   --implicit-check-not='name = "marker"'

module requires_parameter #(parameter int WIDTH);
  logic marker;
  initial marker = 1'b1;
endmodule

module uninstantiated_test_top;
endmodule

// The standalone definition retains identity, and slang's semantic checking
// instance carries the elaborated body even though no design instance exists.
// SOURCE: slang.symbol.definition @{{[^ ]+}} <{{.*}}name = "requires_parameter"
// SOURCE: slang.symbol.instance @{{[^ ]+}} <{{.*}}is_uninstantiated = true
// SOURCE-SAME: referenced_path = "requires_parameter"
// SOURCE: slang.symbol.instance_body
// SOURCE: slang.symbol.variable @{{[^ ]+}} <{{.*}}name = "marker"

// TARGET: talos.sv.symbol.definition @{{[^ ]+}} <{{.*}}name = "requires_parameter"
// TARGET: talos.sv.symbol.definition @{{[^ ]+}} <{{.*}}name = "uninstantiated_test_top"
// TARGET: talos.sv.symbol.instance @{{[^ ]+}} <{{.*}}is_uninstantiated = false
// TARGET-SAME: referenced_path = "uninstantiated_test_top"
// TARGET-NOT: slang.
