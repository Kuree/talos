// RUN: talos --execution-tier=native -O3 %s -o %t
// RUN: %t --seed=29 | FileCheck %s

// A dynamic array with no size constraint keeps its live size. Iterative
// constraints apply to each existing element (IEEE 1800-2023 18.4 and 18.5.8,
// lrm-2023.txt:34423–34426,35141–35157).
module top;
  class C;
    rand bit [7:0] data[];
    rand bit [3:0] token;
    int modulus = 251;
    constraint each { foreach (data[i]) data[i] == i % modulus; }
    constraint late { foreach (data[j]) if (j == 270) data[j] == 255; }
    constraint scalar { token == 9; }
  endclass
  class Q;
    rand bit signed [3:0] items[$];
    constraint bounded { foreach (items[i]) items[i] inside {[-5:-3]}; }
  endclass
  C fixture = new;
  Q queue_fixture = new;
  bit result;
  initial begin
    if (!fixture.randomize())
      $fatal(1, "empty live-size solve failed");
    $display("empty=%0d token=%0d", fixture.data.size(), fixture.token);

    fixture.data = new[4];
    if (!fixture.randomize())
      $fatal(1, "small live-size solve failed");
    $display("small=%0d:%0d,%0d,%0d,%0d token=%0d", fixture.data.size(),
             fixture.data[0], fixture.data[1], fixture.data[2],
             fixture.data[3], fixture.token);

    fixture.data.rand_mode(0);
    fixture.token = 2;
    result = fixture.randomize();
    $display("frozen=%0b size=%0d values=%0d,%0d,%0d,%0d token=%0d", result,
             fixture.data.size(), fixture.data[0], fixture.data[1],
             fixture.data[2], fixture.data[3], fixture.token);
    fixture.data[1] = 36;
    fixture.token = 6;
    result = fixture.randomize();
    $display("frozen-conflict=%0b size=%0d values=%0d,%0d,%0d,%0d token=%0d",
             result, fixture.data.size(), fixture.data[0], fixture.data[1],
             fixture.data[2], fixture.data[3], fixture.token);
    fixture.data.rand_mode(1);

    fixture.data = new[271];
    foreach (fixture.data[i]) fixture.data[i] = 99;
    fixture.token = 3;
    result = fixture.randomize();
    foreach (fixture.data[i])
      if (fixture.data[i] != 99) $fatal(1, "failed solve changed an element");
    $display("failed=%0b size=%0d token=%0d", result, fixture.data.size(),
             fixture.token);

    fixture.late.constraint_mode(0);
    if (!fixture.randomize())
      $fatal(1, "large live-size solve failed");
    foreach (fixture.data[i])
      if (fixture.data[i] != i % 251) $fatal(1, "incorrect element at %0d", i);
    $display("large=%0d:%0d,%0d token=%0d", fixture.data.size(),
             fixture.data[255], fixture.data[270], fixture.token);
    queue_fixture.items = '{0, 0, 0, 0};
    if (!queue_fixture.randomize()) $fatal(1, "retained queue solve failed");
    $display("queue=%0d values=%0d,%0d,%0d,%0d", queue_fixture.items.size(),
             queue_fixture.items[0], queue_fixture.items[1],
             queue_fixture.items[2], queue_fixture.items[3]);
    $finish;
  end
endmodule

// CHECK: empty=0 token=9
// CHECK-NEXT: small=4:0,1,2,3 token=9
// CHECK-NEXT: frozen=1 size=4 values=0,1,2,3 token=9
// CHECK-NEXT: frozen-conflict=0 size=4 values=0,36,2,3 token=6
// CHECK-NEXT: failed=0 size=271 token=3
// CHECK-NEXT: large=271:4,19 token=9
// CHECK-NEXT: queue=4 values=-3,-5,-5,-3
