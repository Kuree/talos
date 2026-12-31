// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O1 --native-scheduler=generic %s -o %t.generic
// RUN: %t.generic | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 10.6.2: the release of a variable that a continuous or a
// procedural assign or an input port drives evaluates the expression again,
// also if nothing in it has changed but the time.
module leaf(input var int port);
endmodule

module top;
  int calls, assigned, counted, late, data;
  logic [7:0] parts;
  real r;
  struct packed {logic [3:0] high, low;} member;
  function automatic int count();
    calls++;
    return calls;
  endfunction

  leaf u(data + $time);
  assign parts[3:0] = $time;
  assign parts[7:4] = 5;
  assign member.high = $time;
  assign member.low = 2;
  assign #2 late = $time;
  int changes;
  always @(assigned) changes++;

  initial begin
    // One evaluation, although the function writes what it reads.
    assign counted = count();
    assign assigned = $time;
    assign r = $realtime + 0.5;
    // CHECK: counted 1 1
    #1 $display("counted %0d %0d", counted, calls);
    force assigned = 4;
    force counted = 9;
    force r = 9.0;
    force parts = 8'hff;
    force member = 8'hff;
    force late = 9;
    force u.port = 9;
    #1 changes = 0;
    #2 release assigned;
    release counted;
    release r;
    release parts;
    release member;
    release late;
    release u.port;
    // Only the bits that are evaluated again keep the forced value for now.
    // CHECK-NEXT: at once 5f f2 0
    $display("at once %h %h %0d", parts, member, late);
    #0 #0;
    // CHECK-NEXT: settled 54 42 4 4 2 2 4.5 0 0
    $display("settled %h %h %0d %0d %0d %0d %0.1f %0d %0d", parts, member,
             u.port, assigned, counted, calls, r, late, changes);
    // CHECK-NEXT: late 4
    #3 $display("late %0d", late);
    // A write from elsewhere wakes the function's assign once.
    calls = 7;
    // CHECK-NEXT: written 8 8
    #1 $display("written %0d %0d", counted, calls);
  end
endmodule
