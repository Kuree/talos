// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// A function need only be called again for the sources it evaluated
// (4.9.2, 11.4.11). The other arm becomes active when sel changes.
module top;
  int q[$] = '{2};
  int a[int];
  bit sel;
  int d, e, reads, tests;
  event first, second;

  function automatic int get();
    reads++;
    return sel ? a[1] : q[0];
  endfunction
  function automatic bit triggered();
    tests++;
    return sel ? second.triggered : first.triggered;
  endfunction

  initial begin
    a[1] = 6;
    assign d = get();
    force e = triggered();
    a[1] = 7;
    ->second;
    #0 $display("inactive %0d %0d %0d %0d", d, reads, e, tests);
    sel = 1;
    #0 $display("select %0d %0d %0d %0d", d, reads, e, tests);
    q[0] = 4;
    ->first;
    #0 $display("old %0d %0d %0d %0d", d, reads, e, tests);
    a[1] = 8;
    #1;
    #0 $display("active %0d %0d %0d %0d", d, reads, e, tests);
    // CHECK: inactive 2 1 0 1
    // CHECK-NEXT: select 7 2 1 2
    // CHECK-NEXT: old 7 2 1 2
    // CHECK-NEXT: active 8 3 0 3
  end
endmodule
