// RUN: %talos -emit-slang %s | FileCheck %s

// Identical parents can share one analyzed Slang body. Check the driver
// facts for the leaf inside each elaborated parent.
// CHECK-DAG: slang.port.connection attributes {{.*}}driven_only_by_input_port{{.*}}formal_path = "top.a.u.p"{{.*}}is_net = true
// CHECK-DAG: slang.port.connection attributes {{.*}}driven_only_by_input_port{{.*}}formal_path = "top.b.u.p"{{.*}}is_net = true

module leaf(input logic p);
endmodule
module middle(input logic p);
  leaf u(p);
endmodule
module top;
  bit v;
  middle a(v), b(v);
endmodule
