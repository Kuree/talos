// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: not %t 2>&1 | FileCheck %s

// IEEE 1800-2023 19.5.2: a repetition repeats the whole item, so 1,2[*2] is
// 1,2 => 1,2 with four transitions, and binname[] has a bin for each.
module covergroup_transition_array_repetition;
  bit [2:0] x;
  int hit, total;

  covergroup cg(int most);
    option.per_instance = 1;
    pair: coverpoint x { bins b[] = (1, 2 [*2]); }
    range: coverpoint x { bins b[] = (0 => 1, 2 [*1:most]); }
    middle: coverpoint x { bins b[] = (0 => [1:2] [*2] => 3); }
    // The same transitions written out are the same bins.
    both: coverpoint x { bins b[] = (1, 2 [*2]), (1, 2 => 1, 2); }
    counted: coverpoint x {
      bins b[] = (1, 3 [*2]), (3 [*2]), (3 => 3), (3 [*3]), (3 => 3 [*2]);
    }
    crossed: cross counted, x { ignore_bins o = !binsof(x) intersect {3}; }
    banned: coverpoint x { illegal_bins b[] = (1, 2 [*2]), (2 [*2]), (1 => 2); }
    single: coverpoint x { bins b[] = (3 [*2:3]); }
    ignored: coverpoint x {
      bins b[] = (1, 2 [*2]);
      ignore_bins i = (1 => 2);
    }
  endgroup
  cg c = new(3);

  initial begin
    foreach_sample('{0, 1, 2, 3, 3, 3});
    void'(c.pair.get_inst_coverage(hit, total));
    $display("pair %0d/%0d", hit, total);
    void'(c.range.get_inst_coverage(hit, total));
    $display("range %0d/%0d", hit, total);
    void'(c.middle.get_inst_coverage(hit, total));
    $display("middle %0d/%0d", hit, total);
    void'(c.both.get_inst_coverage(hit, total));
    $display("both %0d/%0d", hit, total);
    void'(c.single.get_inst_coverage(hit, total));
    $display("single %0d/%0d", hit, total);
    void'(c.ignored.get_inst_coverage(hit, total));
    $display("ignored %0d/%0d", hit, total);
    void'(c.counted.get_inst_coverage(hit, total));
    $display("counted %0d/%0d", hit, total);
    void'(c.crossed.get_inst_coverage(hit, total));
    $display("crossed %0d/%0d", hit, total);
  end

  task foreach_sample(int values[]);
    foreach (values[i]) begin
      x = values[i];
      c.sample();
    end
  endtask
endmodule

// CHECK: ERROR: functional coverage illegal bin '{{.*}}banned.b[1=>2]' sampled
// CHECK-NOT: ERROR
// CHECK: pair 1/4
// CHECK: range 2/14
// CHECK: middle 1/4
// CHECK: both 1/4
// CHECK: single 2/2
// CHECK: ignored 0/3
// CHECK: counted 2/5
// CHECK: crossed 2/5
