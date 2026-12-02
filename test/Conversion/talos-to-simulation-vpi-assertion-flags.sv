// RUN: talos -emit-slang --std=1800-2023 %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos -emit-slang --std=1800-2023 -DLISTCLOCK %s | FileCheck %s --check-prefix=LISTCLOCK

`ifdef LISTCLOCK
module top;
  bit clk, a;
  default clocking cb @(posedge clk);
  endclocking
  property with_list(event e = $inferred_clock);
    @(posedge clk or e) a;
  endproperty
  inferred_list: assert property (with_list());
endmodule
// LISTCLOCK: slang.statement.concurrent_assertion {{.*}}simulation.vpi_assertion_clock_origin = true
`else
module top;
  bit clk, a, b;
  default clocking cb @(posedge clk);
    property owned;
      a;
    endproperty
  endclocking
  property with_default(event e = $inferred_clock);
    @e a;
  endproperty

  explicit_a: assert property (@(posedge clk) a);
  ambient: assert property (a);
  owned_a: assert property (cb.owned);
  mixed_left: assert property ((@(posedge clk) a) and b);
  mixed_right: assert property (b and (@(posedge clk) a));
  default_arg: assert property (with_default());
  explicit_arg: assert property (@(posedge clk) with_default());
  cs: cover sequence (a);
  cp: cover property (@(posedge clk) a);
endmodule

// §16.16(b)(1): a property declared in cb explicitly gets cb's event. An
// otherwise unclocked assertion needs the ambient clock even if it is cb too.
// CHECK-DAG: simulation.vpi_object.anchor {{.*}} hierarchy "top.explicit_a" {{.*}}selector = 649 : i32, value = false
// CHECK-DAG: simulation.vpi_object.anchor {{.*}} hierarchy "top.ambient" {{.*}}selector = 649 : i32, value = true
// CHECK-DAG: simulation.vpi_object.anchor {{.*}} hierarchy "top.owned_a" {{.*}}selector = 649 : i32, value = false
// §16.16.1: reversing equivalent leading terms does not change their origins.
// CHECK-DAG: simulation.vpi_object.anchor {{.*}} hierarchy "top.mixed_left" {{.*}}selector = 649 : i32, value = true
// CHECK-DAG: simulation.vpi_object.anchor {{.*}} hierarchy "top.mixed_right" {{.*}}selector = 649 : i32, value = true
// CHECK-DAG: simulation.vpi_object.anchor {{.*}} hierarchy "top.default_arg" {{.*}}selector = 649 : i32, value = true
// CHECK-DAG: simulation.vpi_object.anchor {{.*}} hierarchy "top.explicit_arg" {{.*}}selector = 649 : i32, value = false
// CHECK-DAG: simulation.vpi_object.anchor {{.*}} hierarchy "top.cs" {{.*}}selector = 649 : i32, value = true{{.*}}selector = 659 : i32, value = true
// CHECK-DAG: simulation.vpi_object.anchor {{.*}} hierarchy "top.cp" {{.*}}selector = 649 : i32, value = false{{.*}}selector = 659 : i32, value = false
`endif
