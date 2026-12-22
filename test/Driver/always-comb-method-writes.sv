// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// What a method, a constructor or a randomize callback writes is no input of
// the always_comb that runs it (IEEE 1800-2023 9.2.2.2.1), but another part of
// the variable, and the same member of another interface instance, stay inputs.
interface bus;
  logic [7:0] x = 0, y = 0;
  function void set(int value); y = value; endfunction
  function int get(); return y; endfunction
endinterface
module top;
  bus i0();
  bus i1();
  virtual bus v = i1, held = i0;
  logic [7:0] other = 0;
  logic [7:0] z = 0, part = 0, made = 0, picked = 0;
  logic [7:0] a, b, c, d;
  int runs;
  class Writes;
    virtual bus u;
    function void member(); u.x = 1; endfunction
    function void low(); part[3:0] <= 5; endfunction
  endclass
  class Counts;
    rand bit k;
    function new(); made = made + 1; endfunction
    function void post_randomize(); picked = picked + 1; endfunction
  endclass
  Writes w = new;
  // The updates are nonblocking, of a part, and what the callbacks read.
  logic [7:0] later = 0, e;
  int deferred;
  class Defers;
    rand bit k;
    function new(); later[3:0] <= later[3:0] + 1; endfunction
    function void post_randomize(); later[7:4] <= later[7:4] + 1; endfunction
  endclass
  Counts counts = new;
  initial w.u = i0;
  always_comb if (w.u != null) begin
    w.member();
    a = v.x + z;
  end
  always_comb begin
    w.low();
    b = part[7:4] + z;
  end
  always_comb begin
    automatic Counts made_here = new;
    c = z + (made != 0);
    runs++;
  end
  always_comb begin
    void'(counts.randomize());
    d = z + (picked != 0);
  end
  always_comb begin
    automatic Defers defers = new;
    automatic int ok = defers.randomize();
    e = z + ok;
    deferred++;
  end
  // An override that no object has updates nothing, and a function that sets
  // and reads a member through functions of the interface does not read it.
  class Reads;
    virtual function int m(); return 0; endfunction
  endclass
  class Updates extends Reads;
    virtual function int m(); other <= 5; v.x <= 5; return 0; endfunction
  endclass
  Reads reads = new;
  logic [7:0] f, g;
  int sets;
  always_comb f = other + reads.m();
  function automatic int set_and_get();
    held.set(4);
    return held.get();
  endfunction
  always_comb begin
    g = set_and_get();
    sets++;
  end
  // The object has the override, which does not write what the method that the
  // call names updates.
  logic [7:0] swapped = 0, both, h, i;
  class Sets;
    virtual function int m(); swapped <= 5; both = 5; return 0; endfunction
  endclass
  class Leaves extends Sets;
    virtual function int m(); both = 5; return 0; endfunction
  endclass
  Leaves leaves = new;
  Sets sets_or_leaves = leaves;
  int calls;
  always_comb h = swapped + sets_or_leaves.m();
  // Every implementation writes this one.
  function automatic int through(); return sets_or_leaves.m(); endfunction
  always_comb begin
    i = both + through();
    calls++;
  end
  initial begin
    #1 w.u = i0;
    // CHECK: 0 1 1 1
    #1 $display("%0d %0d %0d %0d", b, c, d, runs);
    z = 1;
    // CHECK-NEXT: 1 1 2 2 2
    #1 $display("%0d %0d %0d %0d %0d", a, b, c, d, runs);
    i1.x = 3;
    part[7:4] = 2;
    // CHECK-NEXT: 4 3 2 2 2
    #1 $display("%0d %0d %0d %0d %0d", a, b, c, d, runs);
    // CHECK-NEXT: 2 2 22
    $display("%0d %0d %h", e, deferred, later);
    other = 7;
    held.y = 9;
    // CHECK-NEXT: 7 4 1 9
    #1 $display("%0d %0d %0d %0d", f, g, sets, held.y);
    swapped = 6;
    #1 both = 7;
    // CHECK-NEXT: 6 5 1 7
    #1 $display("%0d %0d %0d %0d", h, i, calls, both);
    $finish(0);
  end
endmodule
