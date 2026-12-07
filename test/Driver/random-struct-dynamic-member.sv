// RUN: talos --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A random struct can contain an explicitly random dynamic member (18.4,
// lrm-2023.txt:34431–34444). Each random member can be disabled
// (18.8, lrm-2023.txt:36328–36336).
module top;
  typedef struct {
    rand bit [3:0] scalar;
    rand bit [3:0] data[];
    int cookie;
  } payload;
  class C;
    rand payload value;
    constraint choices {
      value.scalar inside {3, 9};
      value.data.size() == 2;
      foreach (value.data[i]) value.data[i] inside {4+i, 7+i};
    }
  endclass
  typedef struct { rand bit [31:0] data[]; int cookie; } free_payload;
  class Unconstrained;
    rand free_payload value;
  endclass
  typedef struct {
    rand bit [7:0] slots[];
    rand bit [7:0] queue_values[$];
    int cookie;
  } resized_payload;
  class Resized;
    rand resized_payload value;
    constraint sizes {
      value.slots.size() inside {[1:2]};
      value.queue_values.size() == 3;
      foreach (value.queue_values[i]) value.queue_values[i] == 10 + i;
    }
  endclass
  C fixture = new;
  Unconstrained free_fixture = new;
  Resized resized = new;
  initial begin
    int nonzero;
    fixture.value.cookie = 17;
    fixture.value.data = new[3];
    if (!fixture.randomize() with {
      value.scalar == 3;
      value.data[0] == 4;
      value.data[1] == 5;
    }) $fatal(1, "random struct solve failed");
    $display("enabled=%0d data=%0d:%0d,%0d cookie=%0d", fixture.value.scalar,
             fixture.value.data.size(), fixture.value.data[0],
             fixture.value.data[1], fixture.value.cookie);
    fixture.value.scalar = 9;
    fixture.value.data[0] = 7;
    fixture.value.data[1] = 8;
    fixture.value.scalar.rand_mode(0);
    fixture.value.data.rand_mode(0);
    fixture.srandom(13);
    repeat (16) begin
      if (!fixture.randomize() || fixture.value.scalar != 9 ||
          fixture.value.data.size() != 2 || fixture.value.data[0] != 7 ||
          fixture.value.data[1] != 8) $fatal(1, "disabled member was changed");
    end
    $display("disabled=%0d data=%0d:%0d,%0d cookie=%0d", fixture.value.scalar,
             fixture.value.data.size(), fixture.value.data[0],
             fixture.value.data[1], fixture.value.cookie);

    free_fixture.srandom(17);
    free_fixture.value.data = new[3];
    free_fixture.value.cookie = 42;
    if (!free_fixture.randomize())
      $fatal(1, "unconstrained member solve failed");
    foreach (free_fixture.value.data[i])
      nonzero += free_fixture.value.data[i] != 0;
    $display("existing size=%0d nonzero=%0d cookie=%0d",
             free_fixture.value.data.size(), nonzero,
             free_fixture.value.cookie);

    resized.srandom(17);
    resized.value.slots = '{255, 255, 255, 255};
    resized.value.queue_values = '{8};
    resized.value.cookie = 73;
    if (!resized.randomize() || !(resized.value.slots.size() inside {[1:2]}))
      $fatal(1, "size-only member solve failed");
    $display("resized=%0d slots0=%0d queue=%0d:%0d,%0d,%0d cookie=%0d",
             resized.value.slots.size(), resized.value.slots[0],
             resized.value.queue_values.size(), resized.value.queue_values[0],
             resized.value.queue_values[1], resized.value.queue_values[2],
             resized.value.cookie);
    $finish;
  end
endmodule

// CHECK: enabled=3 data=2:4,5 cookie=17
// CHECK-NEXT: disabled=9 data=2:7,8 cookie=17
// CHECK-NEXT: existing size=3 nonzero=3 cookie=42
// CHECK-NEXT: resized=1 slots0=120 queue=3:10,11,12 cookie=73
