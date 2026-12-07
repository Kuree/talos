// RUN: talos -O0 --vpi=off --native-scheduler=auto %s -o %t
// RUN: %t --seed=19 | FileCheck %s --match-full-lines
// RUN: talos -O0 --vpi=off -emit-sim %s | FileCheck %s --check-prefix=RESERVE

// IEEE 1800-2023 18.14.1 (lrm-2023.txt:36820-36843, 88240-88245).
// Each source process gets its own seed and an object draws its seed from
// the source process that creates it. Dynamic forks split their parent's
// stream (lrm-2023.txt:36826-36828, 36891-36898). The checks come from -O0.
// CHECK: initial=e1553540
// CHECK-NEXT: instances=88d81808:351918e4/88d81808:351918e4 fork=c0709e50:85372901
// CHECK-NEXT: streams=a4e627d9:7618b8f4:595d8f5a object=1e legacy=-2145894912 tick=1
// CHECK-NEXT: streams=f06f0ec5:4af5fe0f:0fce104b object=80 legacy=200518935 tick=0
// CHECK-NEXT: streams=aa9017c2:05935679:75e86836 object=cb legacy=-1655525830 tick=1

// RESERVE-LABEL: simulation.func @__talos_root
// RESERVE: simulation.random.reserve_source

// FUSED-LABEL: simulation.func private @__talos_clocked_
// FUSED-NOT: simulation.random.source_enter
// FUSED: %[[TICK:[0-9]+]] = arith.xori {{.*}} : i1
// FUSED-NEXT: simulation.ref.store %[[TICK]] to {{.*}} : i1, !simulation.ref<i1>
// FUSED: simulation.random.source_enter
// FUSED-NEXT: %{{[0-9]+}} = simulation.random.next
// FUSED: simulation.random.source_enter
// FUSED-NEXT: %{{[0-9]+}} = simulation.random.next
// FUSED: %[[OBJECT_BIND:[0-9]+]] = simulation.random.source_enter %arg0 <{source = [[OBJECT_SOURCE:[0-9]+]] : i64}>
// FUSED-NEXT: %{{[0-9]+}} = simulation.call
// FUSED-NEXT: simulation.random.source_leave %arg0, %[[OBJECT_BIND]]
// FUSED: simulation.random.source_enter %arg0 <{source = [[OBJECT_SOURCE]] : i64}>
// FUSED-NEXT: %{{[0-9]+}} = simulation.random.next
// FUSED: simulation.random.distribution

module random_leaf(output logic [31:0] values [0:1]);
  timeunit 1ns;
  timeprecision 1ns;
  for (genvar g = 0; g < 2; ++g) begin : generated
    initial #1 values[g] = $urandom;
  end
endmodule

module top;
  timeunit 1ns;
  timeprecision 1ns;
  class Item;
    rand bit [7:0] data;
  endclass
  bit clk = 0, a, b = 1;
  bit [31:0] first, second, object_draw;
  bit [7:0] object_value;
  int legacy_value;
  int legacy_seed = 23;
  bit tick;
  wire [31:0] left_values [0:1], right_values [0:1];
  bit [31:0] child_first, child_second;
  random_leaf left(left_values), right(right_values);
  assert property (@(posedge clk) a |-> b);
  assert property (@(posedge clk) a |=> b);
  function automatic int next_word();
    return $urandom;
  endfunction
  function automatic bit [7:0] next_object();
    Item item = new();
    if (!item.randomize())
      return 0;
    return item.data;
  endfunction
  always #5 clk = ~clk;
  always @(posedge clk) tick <= ~tick;
  always @(posedge clk) first <= $urandom;
  always @(posedge clk) second <= next_word();
  always @(posedge clk) begin
    object_value <= next_object();
    object_draw <= $urandom;
    legacy_value <= $random(legacy_seed);
  end
  initial begin
    #1;
    fork
      child_first = $urandom;
      child_second = $urandom;
    join
  end
  initial begin
    #2 $display("initial=%08h", $urandom);
    $display("instances=%08h:%08h/%08h:%08h fork=%08h:%08h",
             left_values[0], left_values[1], right_values[0], right_values[1],
             child_first, child_second);
    repeat (3) begin
      #10;
      $display("streams=%08h:%08h:%08h object=%02h legacy=%0d tick=%0d",
               first, second, object_draw, object_value, legacy_value, tick);
    end
    $finish;
  end
endmodule
