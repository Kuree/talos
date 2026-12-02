// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos -emit-slang %s | FileCheck %s --check-prefix=MARK
// RUN: talos -emit-slang -DGENERATE %s | FileCheck %s --check-prefix=GENERATE
// RUN: talos -emit-slang -DINFER %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=INFER
// RUN: talos -emit-slang -DLOOP %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=LOOP
// RUN: talos -emit-slang -DVPICLOCKS %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=VPICLOCK
// RUN: talos -emit-slang -DVPICLOCKS %s | talos-opt --convert-slang-to-talos '--test-talos-edit-attributes=has=simulation.vpi_assertion_clock_origin remove=simulation.vpi_assertion_clock_origin' '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=VPICLOCK --implicit-check-not='selector = 649'

// IEEE 1800-2023 17.3, 17.4: a procedural checker instance's procedures run at
// every time step, on the clock of the instantiation when a formal infers it,
// while its static assertions are queued when the instantiation is reached.
`ifdef VPICLOCKS
// Both sites inherit the same clock and retain separate assertion occurrences.
checker c(bit value, input event e = $inferred_clock);
  a: assert property (@e value);
endchecker
module top;
  bit clk, value;
  always @(posedge clk) begin
    c first(value);
    c second(value);
  end
endmodule
`elsif LOOP
// A child checker's static assertions count as instantiated in the parent, and
// each pass of the loop queues the parent's and the child's with the automatic
// values of that pass.
checker inner(event clk, logic [7:0] a);
  i: assert property (@clk a == 10) $display("inner");
endchecker
checker outer(event clk, logic [7:0] a, b);
  inner child(clk, a);
  p: assert property (@clk a != b) $display("outer");
endchecker
module top;
  bit clk;
  logic [7:0] in, values [0:20];
  always @(posedge clk) begin
    automatic logic [7:0] v = 0;
    for (int i = 0; i < 4; i++) begin
      v = v + 5;
      outer instance_in_loop(posedge clk, in, values[v]);
    end
  end
endmodule
`elsif GENERATE
// A generate block does not take these out of the instance.
checker c(logic a);
  if (1) begin : g
    p: assert #0 (a);
  end
endchecker
module top;
  bit clk;
  logic a;
  always @(posedge clk) c inst(a);
endmodule
`elsif INFER
// IEEE 1800-2023 16.14.6, on the example of 17.5. Two edges leave no unique clock,
// so the default clocking applies. The term the body reads rules out its edge, so
// the other one is the clock.
checker c(logic a, bit dclk, bit c1, bit c2);
  default clocking @(posedge dclk); endclocking
  logic z;
  always_ff @(posedge c1 or posedge c2) p: assert property (a);
  always_ff @(negedge c1 or negedge c2) begin
    q: assert property (a);
    z <= c2;
  end
endchecker
module top;
  bit clk, dclk, c1, c2;
  logic a;
  always @(posedge clk) c inst(a, dclk, c1, c2);
endmodule
`else
checker c(input bit value, input event e = $inferred_clock);
  bit seen;
  always_ff @(e) seen <= value;
  a: assert property (@e value);
endchecker
module top;
  bit clk, en, value;
  always @(posedge clk) if (en) c inst(value);
endmodule
`endif

// The procedure of the checker waits on the clock of its context on its own.
// CHECK: simulation.func private @unit_0(
// CHECK: simulation.suspend.edge posedge %arg1
// CHECK: simulation.assert.sampled_read %arg0 from %arg2

// The enclosing procedure queues the assertion only when `en` holds.
// CHECK: simulation.func private @unit_1(
// CHECK: simulation.suspend.edge posedge %arg1
// CHECK: cf.cond_br
// CHECK: simulation.spawn @unit_1.fork

// Only the assertion of the procedural instance is marked to move.
// MARK-COUNT-1: is_from_assertion
// MARK-NOT: is_from_assertion

// LOOP: simulation.func private @[[UNIT:unit_[0-9]+]](
// LOOP: simulation.suspend.edge posedge
// LOOP: cf.cond_br
// LOOP: %[[V:[0-9]+]] = simulation.packed.unflatten
// LOOP: simulation.spawn @[[UNIT]].fork
// LOOP: simulation.spawn @[[UNIT]].fork.{{[0-9.]+}}(%arg0, %[[V]],
// LOOP: cf.br ^bb{{[0-9]+}}(%[[V]],

// GENERATE-COUNT-1: is_from_assertion
// GENERATE-NOT: is_from_assertion

// INFER: simulation.storage.decl 1 in {{.*}}"top.dclk"
// INFER: simulation.storage.decl 2 in {{.*}}"top.c1"
// INFER: simulation.func private @unit_0.fork.{{[0-9]+}}.0.48({{.*}}%[[P:arg[0-9]+]]: !simulation.ref<i1> {{{[^}]*}}descriptor_id = 1 : i64}
// INFER: simulation.suspend.edge posedge %[[P]]
// INFER: simulation.func private @unit_1.fork.{{[0-9]+}}.0.48({{.*}}%[[Q:arg[0-9]+]]: !simulation.ref<i1> {{{[^}]*}}descriptor_id = 2 : i64}
// INFER: simulation.suspend.edge negedge %[[Q]]

// §37.50: each retained assertion has a root event expression whose source
// clock survived the checker instantiation rewrite.
// VPICLOCK-DAG: simulation.vpi_object.anchor [[FIRST:@[^ ]+]] {{.*}}type 686{{.*}}hierarchy "top.first.a"
// VPICLOCK-DAG: simulation.vpi_object.anchor [[SECOND:@[^ ]+]] {{.*}}type 686{{.*}}hierarchy "top.second.a"
// VPICLOCK-DAG: simulation.vpi_expression.decl {{.*}}type 39{{.*}}symbol = [[FIRST]]> selector 690 handle ordinal 0
// VPICLOCK-DAG: simulation.vpi_expression.decl {{.*}}type 39{{.*}}symbol = [[SECOND]]> selector 690 handle ordinal 0
