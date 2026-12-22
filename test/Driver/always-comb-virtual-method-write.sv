// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A variable that a function reads stays an input of always_comb where only
// some method that a call may select writes it (IEEE 1800-2023 9.2.2.2.1), and
// a method that does write it does not wake its own process. One that a method
// updates with a nonblocking assignment is no input: it would wake the process
// that makes the update.
module top;
  logic [7:0] sh = 0, nb = 0, z = 0;
  logic [7:0] a, b, c;
  int runs;
  interface class I;
    pure virtual function logic [7:0] f();
  endclass
  class Reads implements I;
    virtual function logic [7:0] f();
      return 5;
    endfunction
  endclass
  class Writes implements I;
    virtual function logic [7:0] f();
      sh = sh + 1;
      nb <= nb + 1;
      return 6;
    endfunction
  endclass
  class Base;
    virtual function logic [7:0] g();
      return 5;
    endfunction
  endclass
  class Derived extends Base;
    virtual function logic [7:0] g();
      sh = 0;
      return 6;
    endfunction
  endclass
  Reads reads = new;
  Writes writes = new;
  I h = reads;
  I other = reads;
  logic [7:0] own = 0, d;
  int ownRuns;
  Base base = new;
  function automatic logic [7:0] call(); return h.f(); endfunction
  function automatic logic [7:0] callBase(); return base.g(); endfunction
  function automatic logic [7:0] get(); return sh; endfunction
  function automatic logic [7:0] both(); return nb + other.f(); endfunction
  always_comb begin
    a = get() + call() + z;
    runs++;
  end
  always_comb b = get() + callBase();
  always_comb c = both();
  function automatic logic [7:0] getOwn(); return own; endfunction
  class Counts;
    function void count(); own = own + 1; endfunction
  endclass
  Counts counts = new;
  // A method that the process calls itself.
  always_comb begin
    counts.count();
    d = getOwn() + z;
    ownRuns++;
  end
  initial begin
    // CHECK: 5 5 5 1
    #1 $display("%0d %0d %0d %0d", a, b, c, runs);
    sh = 7;
    // CHECK-NEXT: 12 12 5 2
    #1 $display("%0d %0d %0d %0d", a, b, c, runs);
    h = writes;
    z = 1;
    // CHECK-NEXT: 14 13 8 3
    #1 $display("%0d %0d %0d %0d", a, b, sh, runs);
    other = writes;
    #1;
    // CHECK-NEXT: 3 2
    $display("%0d %0d", d, ownRuns);
    $finish(0);
  end
endmodule
