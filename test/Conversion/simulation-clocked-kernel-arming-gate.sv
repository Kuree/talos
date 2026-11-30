// RUN: talos -emit-sim %s -o - | talos-opt --pass-pipeline='builtin.module(simulation.design(talos-sim-arm-event-combinational,talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels{defer=true}))' | FileCheck %s
// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval sim-opt-level=3 closed-executable=true timing=true' -o /dev/null 2>&1 | FileCheck %s --check-prefix=PLAN

// IEEE 1800-2023 9.4.2: `always @(a or b or mem[0])` and `always @(c)` run
// once their list first changes, and are armed from then on. Until both are
// armed they observe their lists, and the clocked kernel stores directly only
// what the design as it is admits: r and idx (4.5, 10.4.2, 4.6(b)). Once
// both are armed, the first is an always_comb of its list, so a, b and mem are
// stored early too, mem through a delayed update; the second also reads a
// without waiting on it, which keeps c on its NBA. The arming counter changes
// only between activations, so the activation reads it once, and each NBA
// statement of a, b and mem stores early once both blocks are armed and keeps
// its NBA before. The last of them ends the activation, which still commits
// mem's delayed update first.
// CHECK: schedule.arming_counter = array<i64: [[COUNTER:[0-9]+]], 2>
// CHECK-LABEL: simulation.func private @__talos_clocked_
// CHECK: ^[[WAIT:bb[0-9]+]]:  // 2 preds: ^bb0, ^[[DONE:bb[0-9]+]]
// CHECK-NEXT: simulation.suspend.edge posedge %arg1 to ^[[ACTIVATION:bb[0-9]+]]
// CHECK: ^[[ACTIVATION]]:
// CHECK-NEXT: %[[REF:.+]] = simulation.context.storage %arg0[[[COUNTER]]] : !simulation.ref<i32>
// CHECK-NEXT: %[[ARMED:.+]] = simulation.ref.load %[[REF]]
// CHECK-NEXT: %[[ALL:.+]] = arith.constant 2 : i32
// CHECK-NEXT: %[[OPEN:.+]] = arith.cmpi eq, %[[ARMED]], %[[ALL]]
// CHECK-NEXT: arith.constant false
// CHECK-NEXT: %[[FLAG:.+]] = simulation.ref.alloc
// CHECK-NEXT: simulation.logic.constant
// CHECK-NEXT: simulation.packed.unflatten
// CHECK-NEXT: %[[VALUE:.+]] = simulation.ref.alloc
// CHECK-NEXT: simulation.logic.constant
// CHECK-NEXT: %[[INDEX:.+]] = simulation.ref.alloc
// CHECK: simulation.nba.enqueue %{{.+}} to %[[C:arg[0-9]+]] <{site =
// CHECK: cf.cond_br %[[OPEN]], ^[[MDIRECT:bb[0-9]+]], ^[[MKEPT:bb[0-9]+]]
// CHECK-NEXT: ^[[MKEPT]]:
// CHECK-NEXT: simulation.nba.enqueue %[[MV:.+]] to %{{.+}} <{site = {{.*}}> {schedule.pre_arming_nba
// CHECK-NEXT: cf.br ^[[MREST:bb[0-9]+]]
// CHECK-NEXT: ^[[MDIRECT]]:
// CHECK-NEXT: simulation.ref.store %[[MV]] to %[[VALUE]]
// CHECK-NEXT: simulation.ref.store %{{.+}} to %[[INDEX]]
// CHECK-NEXT: %[[TRUE:.+]] = arith.constant true
// CHECK-NEXT: simulation.ref.store %[[TRUE]] to %[[FLAG]]
// CHECK-NEXT: cf.br ^[[MREST]]
// CHECK: simulation.ref.store %{{.+}} to %[[R:arg[0-9]+]] {schedule.eval.nba_equivalent_store}
// CHECK: simulation.ref.store %{{.+}} to %[[IDX:arg[0-9]+]] {schedule.eval.nba_equivalent_store}
// CHECK: cf.cond_br %[[OPEN]], ^[[BDIRECT:bb[0-9]+]], ^[[BKEPT:bb[0-9]+]]
// CHECK-NEXT: ^[[BKEPT]]:
// CHECK-NEXT: simulation.nba.enqueue %[[BV:.+]] to %[[B:arg[0-9]+]] <{site = {{.*}}> {schedule.pre_arming_nba
// CHECK-NEXT: cf.br ^[[BREST:bb[0-9]+]]
// CHECK-NEXT: ^[[BDIRECT]]:
// CHECK-NEXT: simulation.ref.store %[[BV]] to %[[B]] {schedule.eval.nba_equivalent_store}
// CHECK-NEXT: cf.br ^[[BREST]]
// CHECK: cf.cond_br %[[OPEN]], ^[[ADIRECT:bb[0-9]+]], ^[[AKEPT:bb[0-9]+]]
// CHECK-NEXT: ^[[AKEPT]]:
// CHECK-NEXT: simulation.nba.enqueue %[[AV:.+]] to %[[A:arg[0-9]+]] <{site = {{.*}}> {schedule.pre_arming_nba
// CHECK-NEXT: cf.br ^[[AREST:bb[0-9]+]]
// CHECK-NEXT: ^[[ADIRECT]]:
// CHECK-NEXT: simulation.ref.store %[[AV]] to %[[A]] {schedule.eval.nba_equivalent_store}
// CHECK-NEXT: cf.br ^[[AREST]]
// CHECK-NEXT: ^[[AREST]]:
// CHECK-NEXT: cf.br ^[[COMMIT:bb[0-9]+]]
// CHECK-NEXT: ^[[COMMIT]]:
// CHECK-NEXT: %[[SET:.+]] = simulation.ref.load %[[FLAG]]
// CHECK-NEXT: cf.cond_br %[[SET]], ^[[APPLY:bb[0-9]+]], ^[[DONE]]
// CHECK-NEXT: ^[[APPLY]]:
// CHECK-NEXT: %[[MVAL:.+]] = simulation.ref.load %[[VALUE]]
// CHECK-NEXT: %[[MIDX:.+]] = simulation.ref.load %[[INDEX]]
// CHECK-NEXT: %[[MREF:.+]] = simulation.ref.array_element %{{.+}}[%[[MIDX]]]
// CHECK-NEXT: simulation.ref.store %[[MVAL]] to %[[MREF]] {schedule.eval.nba_equivalent_store}
// CHECK-NEXT: cf.br ^[[DONE]]
// CHECK-NEXT: ^[[DONE]]:
// CHECK-NEXT: cf.br ^[[WAIT]]

// The NBAs a and b keep before both blocks are armed never run in a steady
// activation, so a and b get no state private to the eval dispatch; c does.
// PLAN: talos eval local pending roots: 1 {{.*}}

module simulation_clocked_kernel_arming_gate;
  logic clk = 0, go = 0;
  logic [7:0] a = 0, b = 0, c = 0, y, w;
  logic [63:0] mem [0:63] = '{default: 0};
  logic [63:0] r = 0;
  logic [5:0] idx = 0;
  always #5 clk = ~clk;
  always_ff @(posedge clk) if (go) c <= c + b;
  always_ff @(posedge clk) begin
    mem[idx] <= mem[idx] + {56'd0, a};
    r <= mem[idx] ^ mem[idx + 6'd1];
    idx <= idx + 6'd1;
    b <= b + 8'd2;
    a <= a + 8'd1;
  end
  always @(a or b or mem[0]) y = a + b + mem[0][7:0];
  always @(c) w = c ^ a;
  initial #42 go = 1;
  initial begin
    automatic string label = "t";
    repeat (8) @(negedge clk) $display("%s %0d %0d %0d", label, y, w, r);
    $finish;
  end
endmodule
