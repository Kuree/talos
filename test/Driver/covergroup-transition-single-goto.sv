// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 19.5.2: a goto or nonconsecutive repetition of one item is a
// single unbounded sequence. Only a repeat_range that evaluates to 1 makes
// its length 0, not one that starts at 1.
module covergroup_transition_single_goto;
  bit [2:0] x;
  int hit, total;

  covergroup cg(int low, int high);
    option.per_instance = 1;
    a: coverpoint x { bins b = (3 [=1:2]); }
    b: coverpoint x { bins b = (3 [->1:2]); }
    c: coverpoint x { bins b = (4 [->low:high]); }
  endgroup
  cg c = new(1, 2);

  initial begin
    x = 1;
    c.sample();
    void'(c.a.get_inst_coverage(hit, total));
    $display("%0d/%0d", hit, total);
    x = 3;
    c.sample();
    void'(c.a.get_inst_coverage(hit, total));
    $display("%0d/%0d", hit, total);
    void'(c.b.get_inst_coverage(hit, total));
    $display("%0d/%0d", hit, total);
    void'(c.c.get_inst_coverage(hit, total));
    $display("%0d/%0d", hit, total);
  end
endmodule

// CHECK: 0/1
// CHECK: 1/1
// CHECK: 1/1
// CHECK: 0/1
