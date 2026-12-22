// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// The pre_randomize() and post_randomize() that a class does not declare call
// those of its base class, so super.pre_randomize() reaches the nearest
// declared one, and does nothing if there is none (IEEE 1800-2023 18.6.2).
module top;
  int n;
  class Declares;
    rand bit [3:0] q;
    function void pre_randomize(); n += 1; endfunction
    extern function void post_randomize();
  endclass
  function void Declares::post_randomize(); n += 10; endfunction
  class Inherits extends Declares;
    rand bit z;
  endclass
  class InheritsToo extends Inherits;
  endclass
  class Calls extends InheritsToo;
    function void pre_randomize();
      super.pre_randomize();
      n += 100;
    endfunction
    function void unqualified(); post_randomize(); endfunction
  endclass
  // No class above this one declares either of them.
  class Bare;
    int k;
    function void unqualified(); pre_randomize(); endfunction
  endclass
  class CallsBare #(type T = int) extends Bare;
    rand T x;
    function void pre_randomize(); super.pre_randomize(); n += 1000; endfunction
    function void post_randomize(); super.post_randomize(); endfunction
  endclass
  Inherits inherits = new;
  Calls calls = new;
  Bare bare = new;
  CallsBare #(byte) calls_bare = new;
  int made;
  function Bare make(); made++; return bare; endfunction
  initial begin
    void'(calls.randomize());
    // CHECK: 111
    $display("%0d", n);
    void'(calls_bare.randomize());
    // CHECK-NEXT: 1111
    $display("%0d", n);
    // The methods are not virtual: the type of the handle selects them.
    n = 0;
    inherits.pre_randomize();
    // CHECK-NEXT: 1
    $display("%0d", n);
    inherits = calls;
    inherits.pre_randomize();
    // CHECK-NEXT: 2
    $display("%0d", n);
    inherits.post_randomize();
    calls.unqualified();
    // CHECK-NEXT: 22
    $display("%0d", n);
    bare.pre_randomize();
    bare.unqualified();
    make().post_randomize();
    // CHECK-NEXT: 22 1
    $display("%0d %0d", n, made);
    $finish(0);
  end
endmodule
