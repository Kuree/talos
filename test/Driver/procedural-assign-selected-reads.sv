// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// Both arms contribute names, even though only the selected arm runs
// (4.9.2, 10.6). A queue element or event state can change in place.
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
    // CHECK: inactive 2 2 0 2
    // CHECK-NEXT: select 7 3 1 3
    // CHECK-NEXT: old 7 4 1 4
    // CHECK-NEXT: active 8 5 0 5
  end
endmodule
