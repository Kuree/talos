// RUN: %talos -O3 --two-state --vpi=off --dump-ir-after=talos-sim-prepare-design --dump-ir-path=%t.two %s -o %t.dump
// RUN: FileCheck %s --check-prefix=TWO < %t.two
// RUN: %talos -O3 --vpi=off --dump-ir-after=talos-sim-prepare-design --dump-ir-path=%t.four %s -o %t.dump
// RUN: FileCheck %s --check-prefix=FOUR < %t.four

// IEEE 1800-2023 23.3.3.2–3. The wire driven from a variable can use
// private two-state storage. The wire-to-wire connection retains its net.
module leaf(input wire logic [3:0] value);
endmodule
module top;
  logic [3:0] var_source;
  wire [3:0] net_source = var_source;
  leaf from_var(var_source);
  leaf from_net(net_source);
endmodule

// TWO-DAG: simulation.storage.decl {{.*}}hierarchy "top.from_var.value" {{.*}}simulation.initially_undriven
// TWO-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.from_net.value"
// FOUR-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.from_var.value"
// FOUR-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.from_net.value"
