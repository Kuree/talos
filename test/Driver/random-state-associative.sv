// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: not --status=19 %t/native 2> %t/errors | FileCheck %s
// RUN: FileCheck %s --check-prefix=ERROR --implicit-check-not=error: < %t/errors
// ERROR: random-state-associative.sv:[[@LINE+24]]:33: error: constraint state contains X or Z
// REQUIRES: compiled-sampler

// A constraint may loop over an associative array that randomize() does not
// change, or test for membership in one. The loop goes from the first index to
// the last (IEEE 1800-2023 7.9.4, 11.4.13, 12.7.3, 18.5.7.1). An element with
// an X or Z bit is an error (18.3).
module top;
  class Holder;
    logic [3:0] v[int];
  endclass
  class Member;
    rand int x;
    int a[string];
    constraint c { x inside {a}; }
  endclass
  class Loop;
    rand bit [7:0] y;
    int a[int];
    constraint c { foreach (a[k]) y != a[k] + k; y < 4; }
  endclass
  class Guarded;
    rand bit [3:0] y;
    Holder h;
    constraint c { h != null -> y inside {h.v}; }
  endclass
  class Nested;
    rand bit [7:0] y;
    bit selected[int];
    int q[int][$];
    constraint c { foreach (selected[k]) y inside {q[k]}; }
  endclass
  class Names;
    rand bit [7:0] a[4];
    bit [1:0] index[string];
    constraint c { foreach (index[s]) a[index[s]] == 40 + index[s]; }
  endclass

  Member member = new;
  Loop loop = new;
  Guarded guarded = new;
  Nested nested = new;
  Names names = new;
  bit [63:0] seen;
  initial begin
    // CHECK: member empty 0
    $display("member empty %0d", member.randomize());
    member.a["x"] = 5;
    member.a["y"] = 9;
    repeat (60) begin
      void'(member.randomize());
      seen[member.x] = 1;
    end
    // CHECK: member 220
    $display("member %0h", seen);
    loop.a[-1] = 1;
    loop.a[2] = 0;
    seen = 0;
    repeat (60) begin
      void'(loop.randomize());
      seen[loop.y] = 1;
    end
    // CHECK: loop a
    $display("loop %0h", seen);
    // CHECK: guarded 1
    $display("guarded %0d", guarded.randomize());
    guarded.h = new;
    // CHECK: guarded 0
    $display("guarded %0d", guarded.randomize());
    guarded.h.v[3] = 4'b1x00;
    guarded.h.v[5] = 4'b0001;
    // CHECK: guarded unknown 0
    $display("guarded unknown %0d", guarded.randomize());
    guarded.h.v[3] = 4'b1100;
    seen = 0;
    repeat (60) begin
      void'(guarded.randomize());
      seen[guarded.y] = 1;
    end
    // CHECK: guarded 1002
    $display("guarded %0h", seen);
    nested.selected[7] = 1;
    nested.selected[9] = 1;
    nested.q[7] = '{1, 2, 3};
    nested.q[9] = '{3, 4};
    // CHECK: nested 1 3
    $display("nested %0d %0d", nested.randomize(), nested.y);
    names.index["p"] = 1;
    names.index["q"] = 3;
    // CHECK: names 1 41 43
    $display("names %0d %0d %0d", names.randomize(), names.a[1], names.a[3]);
    // Outside of a constraint too.
    // CHECK: procedural 10
    $display("procedural %b%b", 9 inside {member.a}, 4 inside {member.a});
  end
endmodule
