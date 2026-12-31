// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: not %t +WRITE 2>&1 | FileCheck %s --check-prefix=WRITE --implicit-check-not=later
// RUN: not %t +CHILD 2>&1 | FileCheck %s --check-prefix=CHILD --implicit-check-not=later
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s
// RUN: not %t +WRITE 2>&1 | FileCheck %s --check-prefix=WRITE --implicit-check-not=later
// RUN: not %t +CHILD 2>&1 | FileCheck %s --check-prefix=CHILD --implicit-check-not=later

// Check a static local only on the path that writes it. The choice of
// override and the flag are those at evaluation time (4.4.2.9).
// CHECK: updated 7 11
// CHECK-NEXT: read 7 7
// CHECK-NEXT: base 7
// CHECK-NEXT: later 7 12
// WRITE: function 'count' changes 'top.count.randcount' during $strobe
// CHILD: function 'get' changes 'top.Child::get.calls' during $monitor
module top;
  class Base;
    virtual function int get(); return 7; endfunction
  endclass
  class Child extends Base;
    virtual function int get();
      static int calls = 10;
      return ++calls;
    endfunction
  endclass
  Base b = new;
  Child c = new;
  bit update = 1;
  function automatic int count(bit change);
    static int randcount = 6;
    if (change) ++randcount;
    return randcount;
  endfunction
  initial begin
    $display("updated %0d %0d", count(1), c.get());
    $strobe("read %0d %0d", count(0), count(update));
    update = $test$plusargs("WRITE");
    if ($test$plusargs("CHILD")) b = c;
    $monitor("base %0d", b.get());
    #1 $display("later %0d %0d", count(0), c.get());
  end
endmodule
