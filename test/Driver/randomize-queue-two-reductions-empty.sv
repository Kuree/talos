// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 18.5.7.2: a reduction joins the elements that the array has,
// so several reductions of one empty queue or dynamic array hold for the
// identities of their operators and leave the size free to be zero.
class two;
  rand bit [1:0] q[$];
  constraint c { q.size() == 0; q.sum() == 0; q.xor() == 0; }
endclass

class same;
  rand bit [1:0] q[$];
  constraint c { q.size() == 0; q.sum() == 0; q.sum() == 0; }
endclass

class identities;
  rand bit [1:0] q[];
  constraint c { q.size() == 0; q.and() == 3; q.product() == 1; q.or() == 0; }
endclass

class one_expression;
  rand int q[$];
  constraint c { q.size() == 0; q.sum() + q.xor() == 0; }
endclass

class containers;
  rand bit [1:0] q[$];
  rand bit [1:0] p[$];
  constraint c { q.size() == 0; p.size() == 0; q.sum() == 0; p.xor() == 0; }
endclass

// A size() call within a with clause and a uniqueness group.
class nested_size;
  rand bit [3:0] q[$];
  constraint c {
    q.sum() with (int'(item) + int'(q.size())) == 7;
    unique {q};
    q.size() inside {[1:2]};
    q.xor() == 3;
  }
endclass

module randomize_queue_two_reductions_empty;
  two a = new;
  same b = new;
  identities c = new;
  one_expression d = new;
  containers e = new;
  nested_size f = new;
  int q[$];
  initial begin
    $display("%0d %0d %0d %0d %0d", a.randomize(), b.randomize(),
             c.randomize(), d.randomize(), e.randomize());
    $display("std %0d", std::randomize(q) with {
      q.size() == 0; q.sum() == 0; q.xor() == 0;
    });
    // Two elements add 4 for their sizes; one alone would be 6, not 3.
    $display("nested %0d size %0d sum %0d", f.randomize(), f.q.size(),
             f.q.sum() with (int'(item)));
  end
endmodule

// CHECK: 1 1 1 1 1
// CHECK: std 1
// CHECK: nested 1 size 2 sum 3
