// RUN: talos -O0 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// A called function can read an element through another call or a reference
// and change it in place (10.6, 13.5.2).
package p;
  int items[];
  function automatic int first(const ref int a[]);
    return a[0];
  endfunction
endpackage

module child;
  int table_data[int];
endmodule

module top;
  child u();
  int calls, d;

  function automatic int incr(ref int a[int]);
    a[9]++;
    return a[9];
  endfunction

  function automatic int read_both(const ref int a[]);
    calls++;
    return p::first(a) + incr(u.table_data);
  endfunction

  initial begin
    p::items = '{10};
    u.table_data[9] = 0;
    force d = read_both(p::items);
    #1 $display("start %0d %0d", d, calls);
    // CHECK: start 11 1
    p::items[0] = 20;
    #1 $display("element %0d %0d", d, calls);
    // CHECK-NEXT: element 22 2
    u.table_data[9] = 5;
    #1 $display("key %0d %0d", d, calls);
    // CHECK-NEXT: key 26 3
    p::items = '{30, 31};
    #1 $display("array %0d %0d", d, calls);
    // CHECK-NEXT: array 37 4
    p::items[0] = 40;
    #1 $display("new element %0d %0d", d, calls);
    // CHECK-NEXT: new element 48 5
  end
endmodule
