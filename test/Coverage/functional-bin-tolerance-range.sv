// RUN: %talos --std=1800-2023 -O3 --execution-tier=native -o %t %s
// RUN: %t 2>&1 | FileCheck %s
// RUN: %talos --std=1800-2023 -O1 --two-state -o %t.two %s
// RUN: %t.two 2>&1 | FileCheck %s

// IEEE 1800-2023 11.4.13 and 19.5: a tolerance range of an integral or real
// coverpoint spans both sides of its first operand in state bins, transition
// bins and binsof intersect. The bounds have the type of that operand, a real
// tolerance of an integral one truncates, and each operand is evaluated once.
module top;
  int value;
  bit [3:0] narrow;
  real level;
  int calls;

  function automatic int once(int operand);
    calls++;
    return operand;
  endfunction

  covergroup group(int center, int margin);
    low: coverpoint value { bins hit = {[7+%-25]}; }
    negative: coverpoint value { bins hit = {[-7+%-25]}; }
    swapped: coverpoint value { bins hit = {[5+/-(-1)]}; }
    fraction: coverpoint value { bins hit = {[5+/-1.9]}; }
    dynamic: coverpoint value { bins hit[] = {[once(center)+/-once(margin)]}; }
    ignored: coverpoint value {
      bins hit[] = {[0:9]};
      ignore_bins skip = {[center+/-margin]};
    }
    clipped: coverpoint narrow { bins hit = {[15+/-1]}; }
    pattern: coverpoint narrow { wildcard bins hit = {[4'd5+/-4'd1]}; }
    steps: coverpoint value { bins hit = ([center+/-margin] => [20+%-10] [*2]); }
    first: coverpoint value { bins cell_[] = {[0:9]}; }
    second: coverpoint value { bins cell_[] = {[0:9]}; }
    pairs: cross first, second {
      bins hit = binsof(first) intersect {[center+/-margin]};
    }
    exact: coverpoint level { bins hit = {[5+/-0.6]}; bins far = {[9.0:9.5]}; }
    other: coverpoint level { bins hit = {[5.0+/-0.6]}; }
    levels: cross exact, other {
      bins hit = binsof(exact) intersect {[5.0+/-0.6]};
    }
  endgroup

  group cover_ = new(5, 1);

  task automatic step(int next, bit [3:0] next4, real nextLevel);
    value = next;
    narrow = next4;
    level = nextLevel;
    cover_.sample();
  endtask

  initial begin
    step(6, 14, 5.5);
    // CHECK-NOT: reversed
    // CHECK: first 100 0 100 100 33.33 0.00 100 0 0
    $display("first %.0f %.0f %.0f %.0f %.2f %.2f %.0f %.0f %.0f",
             cover_.low.get_inst_coverage(), cover_.negative.get_inst_coverage(),
             cover_.swapped.get_inst_coverage(),
             cover_.fraction.get_inst_coverage(),
             cover_.dynamic.get_inst_coverage(),
             cover_.ignored.get_inst_coverage(),
             cover_.clipped.get_inst_coverage(),
             cover_.pattern.get_inst_coverage(),
             cover_.steps.get_inst_coverage());
    step(22, 0, 0.0);
    step(18, 4, 0.0);
    step(-8, 0, 0.0);
    // CHECK-NEXT: last 100 100 100 1.41 50.00 50.00 calls 2
    $display("last %.0f %.0f %.0f %.2f %.2f %.2f calls %0d",
             cover_.negative.get_inst_coverage(),
             cover_.pattern.get_inst_coverage(),
             cover_.steps.get_inst_coverage(), cover_.pairs.get_inst_coverage(),
             cover_.exact.get_inst_coverage(),
             cover_.levels.get_inst_coverage(), calls);
  end
endmodule
